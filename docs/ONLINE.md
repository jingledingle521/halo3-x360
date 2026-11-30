# Online play (SlopBoxLive) on the Xbox 360 build

Investigation, 2026-11-29. Nothing here is implemented yet.

## How the PC port does it

The PC port's online play is not in the game code. It is in upstream's fake-Xbox layer, `port/sdk/online`:

| Piece | What it does | In the 360 build today |
| --- | --- | --- |
| `live.c` (3.9k lines) | Client for the halo-3-server (`slopboxlive.com`): account and sign-in over HTTP(S), sessions, matchmaking search, stats, friends, invites, NAT hole-punching, UDP relay | Not compiled. `src/x360_lan.cpp` stubs `port_live_*` ("Live off") |
| `live_host.h` | Everything `live.c` needs from the system: TCP, DNS, TLS, a lock, threads, sleep, two file calls (about 25 functions). PC hosts: `live_windows.c` (Winsock, Schannel), `live_linux.c` | Nothing |
| `xlive_offline.cpp` (3k lines) | The Xbox Live API the game calls (`XSession*`, `XUserReadStats`, `XOnlineStartup`, `XTitleServerCreateEnumerator`, friends, invites, ...) on top of `live.c` | Not compiled. Entangled with the PC's content, storage, profile and Guide code |
| `xnet.c`, `lan.c`, `winsock_offline.cpp` | The game's sockets and XNet (secure addresses, keys, QoS) over one plain UDP port; also carry online game traffic, punching and relay | **Compiled** (System Link), host in `src/x360_lan.cpp` |

The server answers plain HTTP: `live.c` uses TLS only for an `https://` server, lists `http://slopboxlive.com` as the
legacy origin, and the server answered `http://` directly (no redirect) on 2026-11-29.

## Where the 360 build hooks in

- The game's sockets and XNet already go through upstream's `xnet.c` / `winsock_offline.cpp` (the link map shows
  `XNetRegisterKey`, `XNetXnAddrToInAddr`, `XNetQosLookup` from `port__sdk__online__xnet.obj`).
- `XSession*`, `XOnlineStartup`, `XTitleServerCreateEnumerator` come from the XDK's static `xav.lib`, and
  `XUserGetSigninState`, `XUserCheckPrivilege`, `XUserGetXUID`, `XUserReadStats` from `xapilib`. They are library
  members, not imports: definitions in our own objects take their place at link time, no thunks.
- Everything else (profiles, saves, content, achievements, the Guide) stays the console's own.

## Plan

### 0. The console's UDP sockets (prerequisite; also System Link)
Online game traffic, punching and relay all ride the System Link socket, so it comes first. An early console run
logged `system link: the host's sockets are not available`; the run of 2026-11-29 (island fix build) logged
`system link: 192.168.1.160:3075 ... broadcasts to 4 destinations`: the socket opens on the BadUpdate console.
`lan_host_startup` now logs both start-up return codes in case it fails again. Done when a console and a PC play a
System Link game.

### 1. `live_host` for the console: `src/x360_live_host.cpp`
TCP through `NetDll_*` like `x360_lan.cpp`, DNS through `NetDll_XNetDnsLookup`, lock / wait / threads / sleep through
Win32, files under `game:\` (the account token). TLS returns "not available": the server is `http://slopboxlive.com`
(`HALO3_LIVE_SERVER` in `halo3_x360.ini`). Compile `live.c`; drop the `port_live_*` stubs. Check `live.c` for
little-endian assumptions as was done for `lan.c` (the console is big-endian). Done when the log shows a sign-in.

### 2. Identity
Map the signed-in console profile to a SlopBoxLive gamertag and token. Our own `XUserGetSigninState` (signed in to
Live once `live.c` is), `XUserCheckPrivilege` (multiplayer allowed), `XUserGetXUID` / name (the server's XUID).
Done when Halo 3's Matchmaking / online menus open instead of asking for Xbox Live.

### 3. Sessions, search, stats
Our own `XSessionCreate/Modify/Join/Leave/Start/End/Delete/MigrateHost/Search*/ArbitrationRegister/WriteStats`,
`XUserReadStats`, `XOnlineStartup/Cleanup`, `XTitleServerCreateEnumerator`: the bodies from `xlive_offline.cpp`, only
this subset, with overlapped (asynchronous) completion done the way the XDK reports it. Done when a console joins a
PC's online custom game, then matchmaking between console and PC.

### 4. Later
Friends and invites (`invite.c`), HTTPS (a small TLS library such as BearSSL built for PowerPC) if the server ever
drops plain HTTP.

## Risks

- **Memory**: about 6 MB physical is free after start-up (no sound). `live.c`'s buffers and threads have to fit.
- **The console's network rules**: plain sockets need XNet security bypassed; how far a BadUpdate console allows
  that is step 0's question.
- **Byte order** in `live.c` and the session structures (`XNADDR`, `XNKID`, search results) written for
  little-endian PCs.
- **The server operator**: the console would use their service over plain HTTP; worth telling them.
