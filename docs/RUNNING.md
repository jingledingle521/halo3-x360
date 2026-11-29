# Running the build, and what running it has shown

This supersedes the "never run" parts of STATUS.md and CHANGES.md.

## 2026-11-28: the main menu and the game run in Xenia (portable configuration)

The portable configuration (docs/PORTABLE.md, default since 24527e1) reaches the Halo 3 main menu and loads into the
game in Xenia Canary (seen by the owner; commit 964fcb1). The main loop runs at about 48 frames a second and every
frame is ended and swapped. Xenia does not log `VdSwap` unless `log_high_frequency_kernel_calls` is on: count frames
with the end_frame diagnostics instead (x360_probe[2..3], printed by the sampler).

Fixes on the way there, each a general rule (commits 24527e1..964fcb1): portable branches everywhere with audited
console-branch exceptions; retail data filled per datum (port/probe/fill specs, then any datum with a known retail
address); statics a header declares extern made external; clang `.set` aliases; 2889 retail address literals made
symbols; console answers to the PC host hooks (src/x360_port_host.cpp); restricted-memory mirror copies; 640 KB main
thread stack; the async I/O completion port initializer.

Diagnostics that stay in the build (cheap): HALO3_X360_SAMPLER=1 in halo3_x360.ini logs every 20 s the main thread's
stack chains and x360_probe[]: [0] the game system being initialized (100 + index for a new map), [6] the main loop
step (1000 + step), [7] the frame count, [2]/[3] frames ended/swapped. Stack frames below the live one are often
left over from earlier calls: trust the step counters first.

Sound plays in Xenia through the kernel render driver (src/x360_host.cpp), despite an early "the device stopped taking
audio" line in the log (start-up timing; to look at, not a blocker).

Next: the console run (8 MB image; the old one ran out of memory), System Link with the PC client, the installer.

## Earlier state (2026-11-27, retail configuration)

## Where it gets to

- **Xbox 360 (JTAG, over XBDM):** through shell start-up, graphics device, all of sound start-up (Waves DSP libraries,
  effects, source voices) and network start-up, into rasterizer initialisation. Stopped there by memory: the game
  takes a fixed 444 MB block and the rest has to hold the image, the heap and Direct3D; a 164 KB vertex buffer could
  not be allocated. The LAN receive queues were then cut by 1 MB (unit-edits.json). Re-run on 2026-11-28 (BadUpdate
  console): same stop, 5 s in, `D3DVertexBuffer_Lock` on a buffer that could not be created, from
  `rasterizer_main_initialize_loading_resources`. Memory is the blocker on hardware: the image's `.data` is 12.57 MB
  against the retail 10.73 MB (code is within 70 KB of retail), and walkmem showed all physical memory committed.
  About 2 MB has to come out of the image (or the heap) before the console gets further than this.
- **Xenia Canary:** further, because memory is not tight there: game initialisation completes, the main menu map
  loads completely (tags, resource pages read and hashed), the loading threads finish and the game enters its main
  loop (`XNotifyPositionUI`, `XamEnableInactivityProcessing`). Shortly after, every thread goes quiet and no frame has
  been presented (`VdSwap` is never called). **This is the open problem.** The screen is black in both.
- Fixed on 2026-11-28: the map load hung (and sometimes crashed Xenia) because the asynchronous I/O arena never created
  its completion port, so no paged-resource read completed. Upstream creates the port in an initializer compiled only
  for PC; unit-edits.json now runs it on the console too.

## The design the hardware forced: the retail data image

Upstream's console code is written to be linked exactly where the retail image is. It reads variables through structs
laid over several units' globals, reaches neighbours by offset, names one variable twice (C and C++ name, class static
and global), and holds about 940 plain retail addresses in tables. Fixing those one by one does not converge, so the
link reproduces the retail data layout instead (tools/gen.py):

- a copy of the retail `.rdata` (from the end of the import table) and `.data` (from the end of the start-up tables,
  the zero-initialised part included) sits **at the retail addresses**; link.sh checks that after every link and
  tools/pads.py corrects the padding;
- every name the metadata gives an address there is defined at that address; words of the copy that point at retail
  code are relocated to this build's function of that name (a stub that reports its name where there is none);
- tools/objtrim.py takes the units' own definitions of those names out of the objects (and packs what is left, which
  the memory budget needs); annotated file-statics move too when the unit lays them out as the retail image does;
- the units' and the libraries' own read-only data is linked behind the copy (section `.urdat`, merged into `.data`):
  otherwise the code would end past the address where the retail `.data` has to start. **The fit is tight: about 1 KB
  spare in front of `.data`.** Removing the XAudio2 library (300 KB of code) is the way to get room; see below.

Rules learned, all measured:

- the compiler reaches **file-static** variables from one another's addresses (and gives some no symbol), so statics
  of a section are kept together or moved together; **external** variables are always reached by their own symbol;
- a unit's definition is only replaced by the retail copy when its bytes are the retail bytes (38 are kept: notes.txt);
- library variables of the installed XDK are never taken from the retail image (different sizes and meaning).

## Other things running it found

| Finding | Fix |
| --- | --- |
| Retail XEX carries 7 resource sections (title SPA data, Waves presets, the security work area) the game asks for by name | tools/retail_resources.py takes them from the owner's image at packaging; `00` and `01` are writable |
| The game claims a fixed 444 MB; ten megabytes of duplicate storage do not fit | objtrim.py packing; LAN queues cut |
| Upstream's `XAudioGetSpeakerConfig` replaced the console's, which XAudio2 calls while opening the output: deadlock | renamed in the port source (unit-edits.json) |
| `XHashMemoryBegin/Update/End` mean something else in the installed XDK (context list) | thunks.txt: branches to the `...SHA1Deprecated` functions |
| Waves import view, font swap tables, network interface pointers: console branches over statics | unit-edits.json, retail-layout-guards.txt |
| A datatype-misalignment exception passed to the game is fatal (its own handler halts) | it was a symptom of broken static layout, not a real unaligned access |

## Test loops

**The current loop (2026-11-29) is in docs/DEBUG-LOOP.md**: incremental rebuild in about 65 s, probes, the
frame-capturing and draw-logging Xenia, draw diffs against retail. What follows is the earlier setup.

**Xenia** (default now): `bash tools/xenia.sh [seconds]`. Copies the built XEX into the game folder
(`D:\Local Halos\h3game`, made once with `tools/extract.py <iso> <folder>`), runs `E:\Emulators\Xenia\xenia_canary.exe`
(portable) for the given time, kills it, copies the log to `build/run/xenia.log`. Useful settings in
`xenia-canary.config.toml`: `log_level` 3 (the script passes it), `log_high_frequency_kernel_calls` (waits, critical
sections: needed to see what a quiet thread is blocked on), `flush_log`. Xenia shows what kernel calls a thread made,
not where it is; a guest access to unmapped memory is a host crash with no guest address.

**Console over XBDM** (better diagnostics, more friction): `tools/deploy.py` (files from the ISO or the XEX; about
1.6 MB/s), `tools/loadwatch.py <host> <xex>` (debugger and notification channel attached before the launch; registers
and a named call chain on a fault), `tools/sample.py <host>` (where every thread is, with call chains: the thing
Xenia cannot do), `tools/run.py`. Launching over a title stopped at a fault usually needs a reboot of the console;
`magicboot` with no arguments returns to the dashboard about two times in three.

## Next

1. The stop after the main loop starts (Xenia: all threads quiet, no frame presented). A silent stop is what the
   console's `tools/sample.py` answers directly (call chains of every thread); in Xenia the only tool is logging from
   our own code. `x360_log_call_chain` in src/x360_host.cpp walks the guest stack and logs a named-able call chain
   (resolve the addresses with build/link/pass2.map - halo3.map is the trial link's); every hash update goes through
   `x360_hash_update`, which reports and parks a thread that hashes unmapped memory.
2. Replace the XAudio2 output in src/x360_host.cpp with the kernel's render driver
   (`XAudioRegisterRenderDriverClient` / `XAudioSubmitRenderDriverFrame`): frees about 300 KB of code and 135 KB of
   data, which the layout and the console's memory both need. In Xenia the XAudio2 sink also stops taking audio.
3. 608 stubs now (functions the retail data points at and the source does not define under a linkable name). Most
   will never be called; the ones that are report their name.
4. An installer XEX that reads the owner's disc, ISO or Games on Demand package and writes the loose files plus this
   build's executable (the owner's request; nothing of the game is distributed).
