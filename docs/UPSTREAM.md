# Taking upstream changes

The overlay never edits `upstream/`. Each thing it needs from upstream is named in one small file, and the build
checks those names before it compiles, so an upstream change that matters shows up as a message, not as a wrong
binary.

## Procedure

```bash
bash update-upstream.sh            # or: bash update-upstream.sh <commit or tag>
```

It fetches, moves the submodule, lists upstream commits that touch files the overlay depends on, rebuilds, and
compares the result with `docs/BASELINE.txt`. If the result is acceptable:

```bash
cp build/summary.txt docs/BASELINE.txt
git add upstream docs/BASELINE.txt
git commit -m "upstream: <old> -> <new>"
```

To back out: `git submodule update upstream`.

## What can stop fitting, and where to fix it

| Message | Cause | Fix |
| --- | --- | --- |
| `prepare: ... found N times, expected M` | Upstream changed text one of the three edits replaces. | Update that entry in `unit-edits.json`, or delete it if upstream's new text compiles as is. |
| `prepare: ... no longer in upstream` | A unit or header the overlay names was renamed or removed. | Update `unit-edits.json`, `unit-flags.txt`, `skip-units.txt` or `upstream-headers.txt`. |
| `compile: N failed` | New or changed game code uses a name the installed XDK spells differently from XDK 6130. | Add the name to `shim/x360_prelude.h` (and the unit to `unit-flags.txt`), or add an entry to `unit-edits.json`. Do not shim `rasterizer/rasterizer_video_mode_types.h` or `math/xenon_matrix_types.h`: that breaks 23 units. |
| `prepare: ... is no longer defined inside a PC-only guard` | Upstream moved or unguarded a definition `enabled-guards.txt` names. | Delete that line; then run the guard fixpoint (below). |
| `FAILED port/sdk/...` | An upstream replacement source uses a construct this compiler lacks, or a new host function. | Extend `shim/x360_clang_compat.h`, add an entry to `unit-edits.json`, or implement the function in `src/x360_host.cpp`. |
| `generated zero-unknown` appears in the summary | Something new is undefined and has no retail address: it would be 4 KiB of zeros. | Usually a definition behind a further guard: run the guard fixpoint. |
| `undefined` goes up in the summary | Upstream refers to something new that only the PC layer (`port/`) defines. | It gets a stub automatically; decide whether the 360 needs a real implementation ([CHANGES.md](CHANGES.md)). |
| `undefined` goes down | Upstream decompiled more of the game. | Nothing: stubs and retail data for those names disappear by themselves. |
| `verify` failures | The generator and the linked image disagree. | A bug in `tools/gen.py`; do not ship that build. |

## The guard fixpoint

After an upstream change adds definitions behind PC-only guards, or after any of the messages above about guards:

```bash
python -I tools/guarded.py --write    # add guards that hold something the link had to generate
bash build.sh compile || python -I tools/reject_guards.py   # turn off the ones the compiler rejects
bash build.sh
```

Repeat until `guarded.py --write` adds nothing and the compile is clean. Rejected guards stay in the file, marked
with `!` and the compiler's error, so they are not tried again.

Any new use of `__builtin_bswap32` in a replacement source fails to compile on purpose: upstream uses it to turn
stream order into little-endian host order, which is wrong on the console. Each use needs its own decision.

## Why this stays mergeable

- Upstream already separates the two targets in the game source: `#if defined(_XBOX) && !defined(__clang__)` is the
  console compiler, `#if !defined(_XBOX) || defined(__clang__)` is the PC build (about 440 uses of each at 684c2ae).
  The 360 build compiles `tu/` with the console compiler, so it takes the console side of every such guard, and
  upstream's PC work arrives already fenced off.
- Upstream's PC-only replacements (`port/probe/tu`, 72 units; `port/probe/extra`; `port/sdk`) are not compiled here.
- Upstream's metadata is read, not copied: `// @address` tags, `metadata/`, and the fill specs in `port/probe/fill`
  drive `tools/gen.py`, so new tags and specs upstream improve the 360 link with no change here.
- The XAudio 1 and XHV declarations are copied from upstream at build time, not stored here.

## New PC guards (lesson from v0.10.1, 2026-12-07)

The portable configuration switches every `#if !defined(_XBOX) || defined(__clang__)` to the PC side unless
`console-branches.txt` keeps it. A clean build does not mean those new PC branches are safe on the console. v0.10 added
a PC render-surface table (host VRAM instead of the EDRAM's tile packing). It compiled and linked, then hung rasterizer
start-up (system 44). After moving upstream, list the guards it added in units this build compiles, and keep the console
side for any that assume the PC's renderer, memory or input. The same commit's surface-creation guard called a helper
behind the inverse guard (`defined(_XBOX) && !defined(__clang__)`), which needs its own entry. Also check
`build/link/gen/manifest.tsv` for new `stub` and `zero-unknown` names: a stub stops the title the first time it runs.
v0.10 also changed how `rasterizer_main.cpp` spells its `.set` aliases, and `tools/gen.py` missed them, so the D3D device
pointer linked as zeros.

## If a change belongs upstream

A fix to the game source that is right for both targets (not a 360-only workaround) is better sent to the original
project than kept as an entry in `unit-edits.json`: once upstream has it, the entry is deleted.
