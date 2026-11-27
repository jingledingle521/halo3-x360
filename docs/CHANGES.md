# What the Xbox 360 build changes, and what is left

Measured against upstream 684c2ae with the XDK at `E:\xdk360\XDK` (compiler set `techpreview\jul12compiler`,
cl 16.10.16045; SDK libraries 2.0.21256). "Done" means it compiles, links and passes `tools/verify.py`. Nothing in
this document has been confirmed by running the game: no build has been run yet.

## How the two builds differ

| Layer | PC build (upstream) | Xbox 360 build (this repo) |
| --- | --- | --- |
| Game source `tu/` (1096 units) | clang, x86-64, with 72 units replaced from `port/probe/tu` | XDK compiler, PowerPC, upstream units as they are (3 with small text edits, 2 skipped) |
| Xbox SDK (`xtl.h`, D3D, XAM, XNet, ...) | reimplemented in `port/sdk` (about 117,000 lines) | the real XDK libraries |
| Data the source does not define | `port/probe/retailfill` + specs, byte swapped, x86 thunks | `tools/gen.py` + the same specs, copied as is |
| Functions the source does not define | implemented in `port/sdk`, `port/probe/extra` | stubs that name themselves and stop (356), to be replaced below |
| Game data files | converted to little-endian at load (`port/data`) | used as they are from the disc |
| Renderer | Vulkan / D3D12 translation of Xenos | the console's own D3D9 |

## Done

1. **Compiler set.** The XDK's main include folder has no C/C++ runtime headers; the build uses the jul12 compiler
   with its own runtime headers and libraries plus the XDK's SDK headers and libraries.
2. **XDK 6130 names** (`shim/x360_prelude.h`, `shim/x360_checked.h`, applied per unit by `unit-flags.txt`):
   `XHashMemoryBegin/Update/End` and `XHASH_STATE` (now `...SHA1Deprecated` / `XHASH_STATE_SHA1`),
   `XN_CUSTOM_GAMEBANNERPRESSED`, `_CHECKED_BASE`, `_ASSIGN_FROM_BASE`. Six units.
3. **XAudio 1 and XHV declarations** (`upstream-headers.txt`): taken from upstream's clean-room headers so the 17
   sound and voice units compile. Declarations only.
4. **Three unit edits** (`unit-edits.json`): an `XVIDEO_MODE` name collision in `cinematics.cpp`, two C++ library
   throw helpers in `state_variable_filter_effect.cpp`, an `XMVECTORI` cast in `rasterizer_resource_definitions.cpp`.
5. **Direct3D internals** (`skip-units.txt`, `shim/d3d9/device.h`): `tu/d3d9/initialize.cpp` and `query.cpp` are
   pieces of the 6130 d3d9.lib and write its private device state. They are left out; the one call the game makes
   into them goes to the public `D3DDevice_BeginConditionalSurvey`. **Needs a run to confirm** occlusion queries.
6. **Undefined data** (`tools/gen.py`): 177 blocks of retail data with 11,920 pointers re-aimed at this link's
   symbols, 85 zeroed blocks, the retail constant pool with 72 names at their retail offsets, 2 thread-local
   variables. All checked in the linked image.
7. **Packaging**: `imagexex` with title ID 4D5307E6.

## Left to do, in the order a run will need them

### A. Start-up (blocks everything)
- **ROCKALL heap, 19 functions.** The game's allocator (`ROCKALL_FRONT_END`, `ROCKALL_BACK_END`). Retail linked a
  prebuilt library. Upstream's replacement is in `port/sdk/kernel`. Needed: an implementation of the same classes
  over the console's own heap.
- **Havok hooks, 13 functions** (`havok_aligned_malloc/free`, thread memory and thread notifications). Small.
- **4 data items with no retail address**: `g_havok_world`, `k_havok_pack_minimum`, `k_havok_pack_maximum`,
  `k_havok_phantom_byte_rounding_bias`. They are zero-filled now, which is almost certainly wrong for the three
  constants. Needed: their addresses (an `// @address` tag upstream, or a line in a fill spec).
- **A way to run it.** Xenia on the PC, or a console with a debug output. Every item below is found by running.

### B. Library code the retail game linked statically and this XDK does not have
- **XAudio 1, 28 functions.** The sound engine (`sound_xaudio_xenon*.cpp`) is written against it. Options: a null
  implementation first (silent game); then real output through XAudio2, or upstream's software mixer
  (`port/sdk/audio`, about 6,000 lines of portable C) with an XAudio2 back end.
- **Bink video, 24 functions** (`BinkOpen` and the decoder's internals). Upstream decodes Bink 1 itself in
  `port/sdk/bink`. First step: make opens fail so movies are skipped, as the game allows.
- **XHV voice, 1 function** (`XHVCreateEngine`): the XDK ships XHV2, a different interface. Voice chat off first.
- **zlib / PNG / JPEG inside d3dx9, 12 functions**: screenshot encoders. Upstream replaces them too.
- **Minidump, 6 functions**: crash reporting. Can stay stubbed.

### C. Game functions the source does not define, 40
Most are virtual members of abstract classes (`c_simulation_event_definition`, `c_restricted_memory_callbacks`):
retail has pure-call slots there, and a stub that stops is the right behaviour. The rest need a look each:
`rasterizer_set_packed_blend_state`, `rasterizer_device_prepare_thread_release`, `render_decorators`,
`game_engine_build_netgame_goal_spawn_influencer`, `main_game_submit_live_request`, `XTLGetLanguage`,
`XShowMarketplaceUI_thunk`, `pix_add_named_counter`, `restricted_memory_copy_*`, `tag_resource_cache_*`,
two `c_network_session_parameter` setters, and three `quick_sort_recursive` instances.

### D. 213 unnamed retail functions that copied tables point to
They come from vtables and RTTI records pulled in with retail data. Each is a stub; one only matters if the game
calls through that slot. Naming them upstream (`metadata/judge-inputs/retail-names.tsv`) resolves them to the
functions the source already defines.

### E. 212 pointers left null
203 are RTTI records pointing at type descriptors (not used by a build without RTTI). 9 are in
`g_bink_sound_tracks`. Listed in `build/link/gen/notes.txt`.

### F. Multiplayer without Xbox Live (the goal)
Upstream's System Link transport is `port/sdk/online`: `lan.c` (the core, portable C, wire format documented as
big-endian with explicit byte packing), `xnet.c` and `winsock_offline.cpp` (the XNet and Winsock functions the game
calls, routed to `lan.c`), and one small host file per platform (`lan_windows.c`, `lan_linux.c`).
- Needed: a `lan_xbox360.c` host file (UDP through the console's sockets, which on an RGH/JTAG console needs
  `XNetStartup` with security bypassed), and linking `xnet.c` + `winsock_offline.cpp` + `lan.c` in place of the XDK's
  XNet for those calls.
- Online play through the project's server is `live.c` (about 3,900 lines) plus `xlive_offline.cpp`; it needs HTTP
  and TLS on the console.
- **Open question:** whether game packets are byte-compatible between a little-endian PC build and the console.
  The transport is; the game payload is written by the game's own bitstream code and has not been examined.

### G. Things that may differ between XDK 6130 and this XDK and only show at run time
The game inlines Direct3D state code from the SDK headers and was written against the 6130 device layout. With this
XDK's headers and library the two agree with each other, but any game code that reaches into the device by fixed
offset (as the two skipped units did) would be wrong. None is known beyond the two skipped units.

## Things deliberately not taken from upstream's PC build
`port/probe/tu` (72 replaced units), `port/probe/extra` (in-game Guide, mouse UI, high frame rate interpolation),
`port/sdk/d3d` (Vulkan/D3D12), `port/data` (byte order conversion), `port/shaders`. In the 72 replaced units,
1,763 changed lines are inside PC-only guards and 2,465 are not; the unguarded ones are written for the PC build's
compiler, data layout or renderer, and the 360 build uses the upstream originals instead.
