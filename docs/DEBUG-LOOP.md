# The debug loop: change, rebuild in about a minute, run in Xenia, read the result

How to find out what the 360 build is doing without a debugger: put a probe in a game unit, rebuild incrementally,
run in a patched Xenia that saves frames and can log draws, and read the probes and frames back. One iteration takes
about 2–3 minutes (65 s rebuild, about a minute in Xenia).

## 1. Rebuild (incremental, about 65 s)

    bash build.sh                # prepare, compile what changed, link, verify, package -> build/out/default.xex
    FORCE=1 bash build.sh        # recompile everything (rarely needed: headers are tracked, see below)

Headers are tracked: every unit is compiled with `/showIncludes` and its header list kept in `build/obj/<unit>.obj.deps`;
a unit rebuilds when its source, its flags or any header it read changed. A change to `shim/x360_clang_compat.h`
(force-included everywhere) still rebuilds all 1090 units, about 8 minutes. Objects compiled before the tracking
existed have no `.deps` and are compared with `shim/` only until their next compile.

Where the time goes (no-change rebuild): prepare 5 s, unit check 1 s, extra sources 9 s, trial link 19 s,
gen.py + final link 25 s, verify and package 2 s.

What makes it fast: `tools/stale_units.py` decides in one Python process which units are up to date (object newer
than the source or its `build/override` copy, and the same flags as `<obj>.recipe`), and only stale units go through
`compile-unit.sh`. The extra sources (`upstream-sources.txt`, `src/*.cpp`) keep `xobj/<name>.obj.recipe` and rebuild only
when changed. **Do not reintroduce per-file shell loops in build.sh**: every `bash`/`grep`/`sed` launched per unit
costs about 0.1 s on Windows (Git Bash), and 1100 units of that was the old 12-minute build.

A rewrite of gen.py in a faster language would not help: the link is the bulk of the remaining minute.

## 2. Probes: what the game is doing, without a debugger

Two global arrays, defined in `src/x360_host.cpp`, are printed to the Xenia log every 20 s by the main-stack sampler
(`HALO3_X360_SAMPLER=1` in `D:\Local Halos\h3game\halo3_x360.ini`):

- `extern "C" volatile unsigned x360_probe[8]`: counters (some are permanent: [0] game system being initialized,
  [2]/[3] frames ended/swapped, [6] main loop step, [7] frame count);
- `extern "C" volatile float x360_probe_f[16]`: values and counts for the investigation at hand.

Log lines look like `x360: probe_f[4] 1128 1128 376 0` (four slots per line). Read them with

    grep -a "x360: probe" build/run/<capture dir>/xenia.log | sed 's/.*x360/x360/' | tail

Run Xenia with `XENIA_LOG_LEVEL=3` for these to appear.

Probes go into game units through **`unit-edits.json`** (never edit `upstream/`): find/replace edits that
`tools/prepare.py` applies to a copy in `build/override`. Rules learned the hard way:

- **Anchors must not contain `#if` / `#else` / `#endif` lines.** prepare.py rewrites the console/portable guards before
  it applies edits, so an anchor containing a guard line is "found 0 times". Anchor on code lines next to the guard.
- `"count"` must be exact; a wrong count stops the build with "the 360 overlay no longer fits upstream".
- Declare the array at the top of the edited unit: `extern "C" volatile float x360_probe_f[16];`.
- Edit the JSON from a **script file** (Write tool, then `python file.py`), not from a bash heredoc: heredocs collapse
  `\n` inside Python strings and break the C++ (`error C2001: newline in constant`). Write the JSON back with
  `json.dumps(e, indent=2, ensure_ascii=False) + "\n"` so the diff stays small.
- Give every diagnostic edit a `"why"` starting "Diagnostics:", and remove them once the bug is fixed.

**Runtime switches beat rebuilds.** A probe or behaviour change that reads `x360_config("NAME")` (declare
`extern "C" const char *x360_config(const char *name);`) is controlled from `halo3_x360.ini`, so one build serves many
experiments (example: `HALO3_NO_MOTION_BLUR=1`). Back the ini up before changing it and restore it afterwards.

## 3. Run in the frame-capturing Xenia

A patched Xenia Canary (source `E:\src\xenia-canary` at the commit the owner runs, 02d2cb5cc; binary in
`E:\Emulators\XeniaDev`, portable, its own config) adds two features. The patch scripts are in
`E:\src\xenia-canary-patches\`:

- `capture.py`: `--capture_frames_dir=<dir> --capture_frames_interval=<s>` saves the guest output as PNG on a timer
  (the F12 screenshot path, no input or screen access needed);
- `drawlog.py`: `--log_draws_after=<s>` logs every draw and EDRAM copy of one frame (`drawlog` lines: primitive, index
  count, vertex/pixel shader ucode hashes, depth/colour/blend/surface registers).

Run a build (or retail `default.xex`) and keep frames:

    bash tools/xenia_capture.sh halo3_x360.xex <seconds> "D:/Local Halos/halo3-x360/build/run/<dir>" <interval>
    XENIA_FLAGS="--log_draws_after=60" XENIA_LOG_LEVEL=3 bash tools/xenia_capture.sh ...

The script kills every `xenia_canary.exe` by name at the end (also the owner's regular Xenia, if open). Look at the
PNGs with the Read tool; compare against retail captured the same way (the main menu at 60–90 s is a good fixed
scene).

Rebuilding Xenia (only when changing a patch): `cmd //c "E:\src\build-xenia.bat"` (sets `VULKAN_SDK=E:\src\vksdk`,
where a glslangValidator built from Xenia's third_party lives; the SPIR-V script skips spirv-opt/spirv-dis when they
are missing), then copy `build/bin/Windows/Release/xenia_canary.exe` to `E:\Emulators\XeniaDev`. On this machine the
plain `python` in cmd is another app's venv: xenia-build.py was changed to call vswhere by absolute path.

## 4. Comparing a frame's draws with retail

Log one frame of each (`draws-retail.txt`, `draws-ours.txt`), then diff the sequences of (vertex shader, pixel
shader) pairs with difflib. Pairs that differ one-for-one at the same positions are the two D3D libraries' own
clear/resolve shaders (retail links the 2007 D3D, we link the XDK's): ignore them. Draws present in retail and absent
in ours are the lead. The frame repeats once per predicated-tiling tile (4 at the menu), so a missing object shows up
as the same gap in every tile; index counts identify it (the main menu sky dome is a 25730-index strip).

## 5. Known traps between the PC port and the console

- **16-byte vector loads and stores.** The PC port's `__lvx` / `__stvx` are unaligned copies; the console's ignore the
  low four address bits. Data the portable branches leave unaligned was read and written 16 bytes off (the node
  orientation scratch buffer, 8 bytes off, made root node matrices garbage: sky culled, menu smeared, physics fed
  garbage). `shim/x360_clang_compat.h` now maps both to the XDK's unaligned forms. `tools/align_check.py` lists named
  data that retail kept aligned and this link does not.
- **The compiler does it too.** The XDK's 2012 compiler forwards an inlined `memcpy` into vector-typed storage into
  `lvx128` loads from the source, assuming the destination's alignment (the motion blur read the player view's
  projection matrices 4 and 8 bytes off). The compat header makes `memcpy` a real call (`#pragma function(memcpy)`).
- **Finding every case:** the patched Xenia's `--log_misaligned_vmx=true` (patch `misalign.py`) logs each guest lvx/stvx
  whose address is not 16-byte aligned, with its guest address; `tools/misaligned_report.py <xenia.log> ours|retail`
  names them. Retail's own list (XMemCpy, CopyMisalignedCachelines, D3DXMatrix*) is deliberate round-down use; any
  other function in ours is a bug. Run it with `XENIA_LOG_LEVEL=1` (warnings) to keep the log small.
- A frame that shows trails of earlier frames where something should be drawn: nothing is drawn there. Find the
  missing draws (section 4), then follow that object back through visibility with probes.

## The loop, in short

1. Form a hypothesis from frames or draw diffs.
2. Add a probe (unit-edits.json, from a script) or a runtime switch.
3. `bash build.sh` (about a minute).
4. `XENIA_LOG_LEVEL=3 bash tools/xenia_capture.sh halo3_x360.xex 50 <dir> 25` (about a minute).
5. Read the probes and frames, and narrow down.
