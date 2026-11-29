# One game configuration for PC and Xbox 360

## Why

Upstream's game units have two versions of about 540 places (220 units), chosen by the compiler:

- `#if defined(_XBOX) && !defined(__clang__)`: the **byte-matching** branch, which compiles to the retail objects
  byte for byte. It is written for the retail image's exact layout: structs laid over several units' globals,
  neighbours reached by offset, tables of retail code addresses written as numbers, data taken from the retail
  image by address.
- `#if !defined(_XBOX) || defined(__clang__)`: the **portable** branch. The PC port compiles the game with clang while
  defining `_XBOX` and `_M_PPCBE`: the game believes it runs on a big-endian Xbox, but every definition it needs is
  in the source and no address of the retail image is assumed. This is the configuration that runs.

Until 2026-11-28 the 360 build compiled the byte-matching branch with the XDK compiler, and had to rebuild the retail
layout around it: the retail data image at the retail addresses (tools/gen.py), objtrim, statics moves, a 1 KB fit
before `.data`, 1.8 MB more memory than retail. Every stop found by running it (thread interfaces, Waves view, font
tables, the looping sound table of retail code addresses, ...) was one more place where that layout assumption broke.

## The structure

The 360 client is built like the PC client: **the portable branches of every unit and header**, with the real XDK as
the platform layer where the PC uses port/sdk.

| Layer | PC port | Xbox 360 client |
| --- | --- | --- |
| Game source | tu/ + include/, portable branches | the same branches (`X360_CONFIG=portable`, tools/prepare.py) |
| Compiler | clang, `_XBOX _M_PPCBE`, big-endian view | XDK compiler, `_XBOX`, real big-endian |
| Xbox SDK | port/sdk (clean-room implementation) | the XDK's libraries and the console kernel |
| Libraries retail linked statically (XAudio 1, Bink, XHV) | port/sdk | the same port/sdk sources (upstream-sources.txt), console hosts in src/ |
| Symbols the source does not define | stubgen: functions report their name, data is zero | the same rule (tools/gen.py, portable mode): no retail data image |
| Data layout | wherever the linker puts it | wherever the linker puts it |

Where the portable branch means "little-endian host" rather than "not byte-matching", the console branch is kept:
`console-branches.txt` lists those, found by tools/portable_audit.py (branches that mention byte order) and read one
by one.

## Retail environment parity

What the retail installation gives the game, reproduced in the XEX and the start-up:

- the main game thread's stack: 640 KB (retail runs `main` on a 640 KB thread: shell_start_main_thread) - link.sh
  `/STACK:0xA0000`;
- the XEX resource sections the game asks for by name (title data, Waves presets, the security area) - from the
  owner's image at packaging (tools/retail_resources.py);
- the fixed physical memory block (`physical_memory_system_malloc(0x1a790000, 0xa5470000)`), the file cache size, the
  title ID 4D5307E6 and the disc layout (game files next to the executable);
- the kernel services retail XAudio 1 used: the render driver (src/x360_host.cpp).

## Steps

1. tools/prepare.py `X360_CONFIG=portable`: switch every unit's and header's clang guard to the portable branch
   (headers into build/override/include, searched before upstream's), except console-branches.txt.
2. Compile all units; fix what the XDK compiler does not accept in the portable branches generically
   (shim/x360_clang_compat.h), not unit by unit.
3. tools/gen.py portable mode: stubs, thunks, thread-local data and aliases only; no retail data image, no objtrim,
   no pads, no layout checks.
4. Run in Xenia to the main menu; then on the console.
5. The retail configuration stays available (`X360_CONFIG=retail`) for comparing.
