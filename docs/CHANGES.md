# What the Xbox 360 build changes, and what is left

Measured against upstream 684c2ae with the XDK at `E:\xdk360\XDK` (compiler set `techpreview\jul12compiler`,
cl 16.10.16045; SDK libraries 2.0.21256). "Done" means it compiles, links and passes `tools/verify.py`. Nothing in
this document has been confirmed by running the game: no build has been run yet.

## How the builds differ

| Layer | PC build (upstream) | Xbox 360 build (this repo) |
| --- | --- | --- |
| Game source `tu/` (1096 units) | clang, x86-64, with 72 units replaced from `port/probe/tu` | XDK compiler, PowerPC, upstream units (6 skipped, 3 with text edits, 76 guards switched on) |
| Xbox SDK (`xtl.h`, D3D, XAM, XNet, ...) | reimplemented in `port/sdk` | the real XDK libraries |
| Library code retail linked statically (heap, XAudio 1, Bink, XHV, zlib) | `port/sdk` | the same `port/sdk` sources, compiled for the console, on `src/x360_host.cpp` |
| Data the source does not define | `port/probe/retailfill` + specs, byte swapped | `tools/gen.py` + the same specs, copied as is |
| Functions the source does not define | implemented in `port/sdk`, `port/probe/extra` | stubs that name themselves and stop (263) |
| Game data files | converted to little-endian at load (`port/data`) | used as they are from the disc |
| Renderer | Vulkan / D3D12 translation of Xenos | the console's own D3D9 |

Upstream's source has a third audience besides these two: its own byte-matching console build, which takes anything
the source does not define from the retail image by address. That is why definitions the PC needs sit behind
`#if !defined(_XBOX) || defined(__clang__)`: the matching build must not see them. This build is a console build
that is relinked, so it needs them too (item 6 below).

## Done

1. **Compiler set.** The XDK's main include folder has no C/C++ runtime headers; the build uses the jul12 compiler
   with its own runtime headers and libraries plus the XDK's SDK headers and libraries.
2. **XDK 6130 names** (`shim/x360_prelude.h`, `shim/x360_checked.h`, per unit in `unit-flags.txt`): six units.
3. **XAudio 1 and XHV declarations** (`upstream-headers.txt`): from upstream's clean-room headers.
4. **Three game unit edits** (`unit-edits.json`): `cinematics.cpp`, `state_variable_filter_effect.cpp`,
   `rasterizer_resource_definitions.cpp`.
5. **SDK library fragments left out** (`skip-units.txt`): two pieces of the 6130 d3d9.lib (the one call the game
   makes into them goes to the public `D3DDevice_BeginConditionalSurvey`, `shim/d3d9/device.h`) and four pieces of
   the 6130 d3dx9.lib image encoders. **Needs a run to confirm** occlusion queries and screenshots.
6. **Definitions behind PC-only guards** (`enabled-guards.txt`, `tools/guarded.py`, `tools/reject_guards.py`):
   76 guards switched on, 19 tried and rejected because the console compiler cannot build their contents (C++11
   aggregate initialisation in the GPU shader tables, `__builtin_trap`, a symbol alias attribute). The rejected ones
   stay generated from the retail image.
7. **Library code from upstream's own replacements** (`upstream-sources.txt`, `shim/x360_clang_compat.h`):
   19 `port/sdk` sources compiled as they are: the Rockall heap, the Bink 1 decoder, the XAudio 1 engine with its
   XMA2 decoder and software mixer, zlib, the XHV voice engine and codec. Five text edits make them fit this compiler
   and this byte order (`unit-edits.json`): brace-initialised temporaries in two files, a symbol defined by GNU
   assembly, and two bit readers that assumed a little-endian host.
8. **Console host layer** (`src/x360_host.cpp`): what those sources ask of their host. Audio out through XAudio2
   (16-bit PCM, stereo or 5.1, 48 kHz), two threads, a clock, the log. No microphone yet.
9. **Undefined data** (`tools/gen.py`): 53 blocks of retail data with pointers re-aimed, 48 zeroed blocks, the
   retail constant pool with 63 names at their retail offsets, 2 thread-local variables, one block with two names
   (`joined-symbols.txt`), and two name-matching rules that resolved the four items with no retail address.
10. **Packaging**: `imagexex` with title ID 4D5307E6.

## Left to do

### A. A way to run it
Xenia on the PC, or a console with debug output. Everything below this line is found or confirmed by running.

### B. To confirm in the host layer and the replacements
- XAudio2 accepting 16-bit PCM in native byte order; the choice of hardware threads 5 and 4.
- Nothing more being needed after Bink writes into a texture (`port_vk_texels_written` is a no-op here).
- Byte order elsewhere in the 19 replacement sources (two sites corrected; none other found by search).
- Whether the software mixer keeps up on the console's CPU. Upstream wrote it for PCs.

### C. Game functions that still need a body (about 21)
`XTLGetLanguage`, `XShowMarketplaceUI_thunk`, `main_game_submit_live_request`, `pix_add_named_counter`,
`rasterizer_set_packed_blend_state`, `rasterizer_device_prepare_thread_release`, `render_decorators`,
`restricted_memory_copy_aligned_blocks`, `restricted_memory_copy_unaligned_blocks`,
`sound_xaudio_waves_allocation_size`, `tag_resource_cache_module_get_section`,
`tag_resource_cache_module_section_count`, `tag_resource_cache_next_readable_memory_range`, three
`quick_sort_recursive` instances, two `c_network_session_parameter` setters, a `c_http_stored_buffer_downloader`
assignment, and three `c_restricted_memory_callbacks` members. Where retail has the function, `tools/disasm.py` shows
it.

### D. Stubs that are correct as stubs (about 32)
- 8 Havok hooks: retail folds them into a single trap; upstream's comments call them unreachable.
- About 18 virtual members of abstract classes: retail has pure-call slots.
- 6 minidump helpers: crash reporting only.

### E. 210 unnamed retail functions that copied tables point to
From vtables and RTTI records pulled in with retail data. One matters only if the game calls through that slot.
Naming them upstream (`metadata/judge-inputs/retail-names.tsv`) resolves them to functions the source defines.

### F. 212 pointers left null
203 are RTTI records pointing at type descriptors (unused without RTTI). 9 are in `g_bink_sound_tracks`' retail
neighbourhood. Listed in `build/link/gen/notes.txt`.

### G. Microphone capture
`xhv_host_capture_*` in `src/x360_host.cpp` report no device. Voice is receive-only until they are written.

### H. Multiplayer without Xbox Live (the goal)
Upstream's System Link transport is `port/sdk/online`: `lan.c` (portable C, wire format documented as big-endian
with explicit byte packing), `xnet.c` and `winsock_offline.cpp` (the XNet and Winsock functions the game calls,
routed to `lan.c`), and one small host file per platform (`lan_windows.c`, `lan_linux.c`).
- Needed: add those three sources to `upstream-sources.txt`, write the console's host file in `src/` (UDP through
  the console's sockets, which on an RGH/JTAG console needs `XNetStartup` with security bypassed), and keep the XDK's
  XNet from also defining the same functions.
- Online play through the project's server is `live.c` (about 3,900 lines) plus `xlive_offline.cpp`; it needs HTTP
  and TLS on the console.
- **Open question:** whether game packets are byte-compatible between a little-endian PC build and the console.
  The transport is; the game payload is written by the game's own bitstream code and has not been examined.

### I. XDK 6130 against this XDK
The game inlines Direct3D state code from the SDK headers and was written against the 6130 device layout. With this
XDK's headers and library the two agree with each other, but any game code that reaches into the device by fixed
offset (as the two skipped units did) would be wrong. None is known beyond those two.

## Things deliberately not taken from upstream's PC build
`port/probe/tu` (72 replaced units), `port/probe/extra` (in-game Guide, mouse UI, high frame rate interpolation),
`port/sdk/d3d` (Vulkan/D3D12), `port/data` (byte order conversion), `port/shaders`, and the PC host files.
