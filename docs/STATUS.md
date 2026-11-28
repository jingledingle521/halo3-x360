# Status

As of 2026-11-27, upstream 684c2ae.

| Step | State |
| --- | --- |
| Compile, game | 1090 of 1096 units; 6 left out on purpose (`skip-units.txt`) |
| Compile, upstream replacements | 19 upstream `port/sdk` sources (heap, Bink, XAudio 1, XMA, zlib, XHV) plus `src/x360_host.cpp` |
| Link | 0 undefined symbols (208 before the generated object; 404 at the first link) |
| Verify | every generated pointer, data block, pool name and stub checked in the linked image: 0 failures |
| Package | `build/out/default.xex`, 7.9 MB, title ID 4D5307E6 |
| Run | **Never run.** No emulator installed, no console attached |

## What is still a stub (263)

| Count | What | State |
| --- | --- | --- |
| 210 | Unnamed retail functions that copied tables point to | Only matter if called through that slot |
| 8 | Havok thread and memory hooks | Correct as stubs: retail folds them into one trap ("unreachable") |
| about 18 | Virtual members of abstract classes | Correct as stubs: retail has pure-call slots |
| 6 | Minidump helpers | Crash reporting only |
| about 21 | Game functions that need a body | See [CHANGES.md](CHANGES.md), section C |

Gone since the first link: the heap allocator (19), XAudio 1 (28), Bink (24), XHV (1), the d3dx image encoders (12),
and four data items that had no retail address.

## What has not been checked by anything

- That the XEX boots.
- The 360 host file (`src/x360_host.cpp`): XAudio2 output format, thread placement, the no-op after Bink writes a
  texture. Each is marked "to confirm" in the source.
- Byte order in upstream's replacement sources. They were written for little-endian PCs. Two bit readers that load
  stream bytes as host words are corrected (`unit-edits.json`); a search for other multi-byte loads and for the words
  "little-endian" found no more, but that is a search, not a proof.
- Microphone capture is not implemented (voice is receive-only). Multiplayer without Xbox Live is not started.

Numbers to compare a later build against are in [BASELINE.txt](BASELINE.txt).

## Notes for whoever continues

- The relocation encodings `tools/coff.py` writes were measured against the XDK linker, not taken from documentation:
  ADDR32 addend in place; REL24 addend = displacement - offset in section; REFHI field = adjusted high half of the
  displacement with PAIR = its low half; REFLO field = low half.
- The retail image has no usable relocation table. In data without a fill spec, `tools/gen.py` treats a word as a
  pointer when it falls inside the image's address range, as upstream's `datagen` does.
- An unnamed address in writable retail data is never copied: a second copy of a game global would silently diverge
  from the one the source defines. The pointer is left null and listed in `build/link/gen/notes.txt`.
- Switching guards on is a fixpoint: a newly compiled definition can refer to others behind further guards. Run
  `tools/guarded.py --write`, build, `tools/reject_guards.py`, and repeat until `guarded.py --write` adds nothing.
- `tools/disasm.py <rva or name>` disassembles the retail image, with names from upstream's metadata.
- In Git Bash here, backslash escapes inside Python heredocs get collapsed; write Python to a file instead.
