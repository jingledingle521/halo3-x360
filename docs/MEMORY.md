# Console memory: where it goes, and what the PC port made bigger than it needs to be

Measured 2026-11-29: free physical memory after each start-up step (`x360_memory_checkpoint`), on the console
(`build/run/console_fix.log`, sound off) and in Xenia (sound on), and the image's data against retail
(`tools/data_diff.py`). With sound off the console has about **6 MB free** once start-up is done; the software
audio engine needs about 8 MB physical, so sound does not fit.

## The big items, and whose they are

| Step | Console | Whose | Notes |
| --- | --- | --- | --- |
| The game's fixed block (`physical_memory_map.cpp`, checkpoint 1002) | 423 MB | the game, as retail | Not reducible without changing the game. |
| Direct3D device (1030 -> 1031) | 3.7 MB | the console's D3D | Same as retail. |
| Render targets (1032 -> 1033, `rasterizer_main_initialize_surfaces`: 68 surface groups through `XPhysicalAlloc`) | 18.7 MB | the game, as retail | `rasterizer_render_targets.cpp` and `rasterizer_d3d_allocations.cpp` have no PC branches. |
| **Software audio engine** (`port/sdk/audio/xaudio_engine.cpp`) | about 8 MB physical, 22.8 MB requested (Xenia) | **PC port** | Retail used XAudio 1 with hardware XMA decoding. See below. |
| Network start (system 9, `network_initialize`) | 0.9 MB | console XNet, sized by `lan.c` | 40 KB in Xenia. The console's stack allocates real socket buffers. |
| Image data over retail | about 1 MB | **PC port** and this build | Static buffers below. |

## PC-port items that are larger than the console needs

1. **Audio resampler buffers: about 17 MB of the audio engine.** `XAudioCreateSourceVoice` sizes every voice's FIFO
   for its largest possible pitch shift, up to 6 octaves: `rate/48000 * 2^6 * 2 * 256` samples, 128 KB per mono and
   256 KB per stereo voice. Measured: one allocation site, 17,295 KB in 119 allocations. Sounds almost never shift
   that far. Fix: allocate for a small range and grow the FIFO when a voice's pitch needs more (nothing audible
   changes). Expected: 17 MB down to about 1-2 MB.
2. **The rest of the audio engine: about 5.5 MB requested.** Per-voice mix buffers, effects slots (`create_effects`:
   the effect's query size + 1 KB per voice), voices created up front for sounds that are not playing. To look at
   after (1).
3. **`waves_bypass.c` `g_states`: 278 KB static.** State for the Waves effects stand-in, sized for every voice.
4. **`lan.c` `g_lan`: 348 KB static**, plus about 0.9 MB of console socket buffers at start. Limits sized for a PC
   (socket, key, peer and QoS tables; 16 KB receive buffers). Can be cut to what Halo 3 asks for in its
   `XNetStartupParams`.
5. **`xhv_voice.c` `g_remote`: 108 KB static.** Voice chat receive state; microphone capture is not implemented, so
   only the receive half is in use.
6. **Two audio output rings: 96 KB (`src/x360_host.cpp` `g_ring`) and 48 KB (`audio_output.c` `g_ring`).** Check
   whether both are used on the console.
7. **This build's settings table: 65 KB + 16 KB** (`src/x360_config.cpp`, raised for long `HALO3_INPUT_SCRIPT`
   lines). Can keep long values without fixed 2 KB slots for every setting.

Items 3-7 together are about 1 MB of static data and about 1 MB at start-up: worth doing, but item 1 is what makes
sound fit.

## Results (2026-11-29)

Done: (1) the FIFO grows on demand (`unit-edits.json`, `xaudio_engine.cpp`); (3) `waves_bypass.c` allocates its
states on first use (the game created none in Xenia through the Sierra 117 opening with sound on); (4)
`LAN_SOCKET_LIMIT` 16 -> 6 (Halo 3 opens two sockets); (7) `x360_config.cpp` points settings into the file buffer.
(5) and (6) kept: voice chat receive state is needed online, and both audio rings are in use.

- Xenia, sound on: audio heap 22.8 MB -> 6.1 MB requested (the FIFO site 17.3 MB -> 0.55 MB), 6.3 MB after the
  Sierra 117 opening.
- Console, sound off: 6,128 -> 6,640 KB free after start-up (the static trims).
- Console, sound on: still does not fit. 9,828 KB free before sound; the audio host's start (checkpoint 1001) takes
  1.3 MB and the audio engine (1020) 8.4 MB, leaving 48 KB; then `D3DVertexBuffer_Lock` in
  `rasterizer_main_initialize_loading_resources` fails (crash, back to Aurora). The systems after sound need about
  3.2 MB, so sound has to shrink by 3-4 MB more.

What the audio engine still takes on the console (requested, from the heap site report): XMA decoders 1,988 KB (one
per stream of every voice, created up front), per-stream state 1,355 KB, voice records 1,173 KB (134 voices, 8.7 KB
each), FIFOs 548 KB, effect slots 433 KB, mix buffers 327 KB; about 2.6 MB more of the 8.4 MB is outside that heap
(the XAudio2 render driver, the game's own sound buffers). Next: create decoders and stream state when a voice
first plays instead of with the voice, slim the voice record, and find the 2.6 MB outside the heap.

A side finding: upstream's comments say the game's master limiter is a Waves L360 on its master submix, but the game
created no Waves state: the build may be running without that limiter (clipping on loud scenes). To look at once sound
plays.

## The long-term option

Decode XMA on the console's hardware through XAudio2 (in this XDK), like retail decoded through XAudio 1, instead of
the PC port's software decoder and mixer. That removes most of the audio engine's memory, but is a larger change than
(1).
