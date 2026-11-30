# System Link with the PC builds

State on 2026-11-29: this build (in Xenia) and the PC build v0.8.14 play System Link matches in both directions
(either one hosts). Not yet run on the console against a PC.

## The rule

Halo 3's networking was written for one platform, so wherever its code sends **raw memory** (`write_raw_data`, a
`memcpy` into a packet, a checksum over a struct) the bytes are in that machine's order. The PC port is little-endian,
the console big-endian, and PC-to-PC (or console-to-console) never notices. Everything numeric that travels as raw
memory is kept in the **PC's little-endian form** on the console. The PC build is not changed.

Every such fix is in `unit-edits.json` (or `src/`) behind `#if defined(_XBOX) && !defined(__clang__)`, the identity
elsewhere, so the overlay stays mergeable.

## What was fixed, layer by layer

| Layer | Fix | Where | Symptom before |
| --- | --- | --- | --- |
| Socket | marked insecure (`setsockopt` option `0x5801`) | `src/x360_lan.cpp` | the console sent but heard nothing |
| Search | nine plain `defined(__clang__)` guards that chose data take the portable branch | `network_search.cpp`, networking UI, entity promotion, biped death | game browser crash; no search results |
| Addresses | `XNADDR`'s ina, inaOnline, wPortOnline little-endian (`xn_load32`/`xn_store32`) | `lan.c` | PC host: join refused, address-invalid |
| VDP | the game-data size word swapped at the wire (`x360_vdp_swap`) | `lan.c` | VDP from the PC dropped as malformed |
| Messages | the CRC word of every in-band message (`x360_crc_wire`) | `network_message_queue.cpp` | every message dropped; joins timed out |
| Membership | the checksum over the PC's image of the shared membership (`x360_membership_pc_words`) | `network_session_membership.cpp` | client re-hosted alone (blank map, game) |
| Parameters | cleared, updated, change-request masks (`X360_WIRE64`) | `network_session_parameters.cpp`, `network_messages_session_parameters.cpp` | wrong parameters applied; client left |
| Simulation | variant string ids, pickup count, surface group index, dead location, boundary sizes (`x360_swap_wire`) | `simulation_game_*.cpp` | PC crashed at game start on a console host |

The membership image follows the XDK compiler's own layout (`/d1reportAllClassLayout`): values the update carries as
integers go to little-endian; what it carries as raw bytes (secure addresses, nonces, player identifiers, XUIDs, the
bandwidth estimate, the two addresses stored in the bandwidth fields) stays as it is.

## Left to look at

- **Aim assist data** (`unit_control_encode`, 36 raw bytes): layout not checked; aiming across machines may be off.
- **Spectator camera identifier** (`simulation_camera_update`, 96 raw bits).
- A few 53-byte channel packets the Xenia client did not read (`result 1`) during a match.
- On the console: the real network stack (the rig ran in Xenia).

## The rig

- `D:\Local Halos\h3game\halo3_x360.ini`: `HALO3_LAN_LOG=1`, `HALO3_LAN_TRACE=1`, `HALO3_LAN_PEER=<PC>`,
  `HALO3_LAN_ADDRESS=<PC>` (Xenia's XNet reports 127.0.0.1).
- Xenia patched for System Link: `E:\src\xenia-canary-patches\socket_byte_order.py` (its `SendTo`/`RecvFrom` swapped
  the address and port).
- `tools/pc_lan_log.ps1 -Trace`: the installed PC build with its System Link log, `build/run/pc_lan.log`.
- `tools/decode_oob.py <log>`: decodes the out-of-band messages (join, connect, refusals) in a trace.
- The console build logs `x360 net:` lines (`x360_net_logf`): packets with no channel or not read, messages received
  and sent, membership and parameter results.
