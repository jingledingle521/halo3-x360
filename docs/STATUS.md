# Status

As of 2026-11-27, upstream 684c2ae.

| Step | State |
| --- | --- |
| Compile | 1094 of 1096 units; 2 left out on purpose (`skip-units.txt`) |
| Link | 0 undefined symbols (404 before the generated object) |
| Verify | 11,920 pointers, 177 data blocks, 72 pool names, 356 stubs checked in the linked image: 0 failures |
| Package | `build/out/default.xex`, 7.4 MB, title ID 4D5307E6 |
| Run | **Never run.** No emulator installed, no console attached |

The XEX contains 356 function stubs that stop the game when reached. The heap allocator ones are reached at start-up,
so this build is not expected to get past start-up. Audio, video playback and multiplayer without Xbox Live are not
started. The full list, in order, is in [CHANGES.md](CHANGES.md).

Numbers to compare a later build against are in [BASELINE.txt](BASELINE.txt).

## Notes for whoever continues

- The relocation encodings `tools/coff.py` writes were measured against the XDK linker, not taken from documentation:
  ADDR32 addend in place; REL24 addend = displacement - offset in section; REFHI field = adjusted high half of the
  displacement with PAIR = its low half; REFLO field = low half.
- The retail image has no usable relocation table. In data without a fill spec, `tools/gen.py` treats a word as a
  pointer when it falls inside the image's address range, as upstream's `datagen` does.
- An unnamed address in writable retail data is never copied: a second copy of a game global would silently diverge
  from the one the source defines. The pointer is left null and listed in `build/link/gen/notes.txt`.
- In Git Bash here, backslash escapes inside Python heredocs get collapsed; write Python to a file instead.
