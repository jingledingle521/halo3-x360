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

## The port menu (Back), 2026-11-30

The PC build's in-game Guide (`port/sdk/xam/guide.c`, drawn by `port/probe/extra/guide_ingame_ui.cpp`) holds the
port's own pages: SlopBox Live sign-in, friends, messages and game invites, and lobby codes. On the console the Guide button is the system's, so the same menu opens on **Back** while the game is in its
menus (main menu, lobbies; in a game Back stays the scoreboard). A hint, "(Back) Port Menu", sits under the main
menu's "(Start) Settings" (in the lobbies, under their legend row).

- Compiled as they are: `guide.c`, `guide_ingame.c`, `guide_ingame_ui.cpp`, `guide_menu.cpp`, `invite.c`,
  `kbm_bindings.c` (unit-edits.json: C99 initializers, a lambda and range-for loops rewritten for the XDK compiler).
- Pages the system Guide has are taken out (Profiles, Achievements, Recent Players, Sign Out, Close Game). Upstream
  v0.9.1 moved the PC settings out of the Guide into the game's Start menu, which the console keeps as retail's
  (console-branches.txt), so System Link, 4-player co-op and the keyboard and mouse are set in `halo3_x360.ini` only
  (HALO3_LAN, HALO3_COOP_4P, HALO3_BIND_*) until the port menu gets a console settings page.
- `src/x360_port_menu.cpp`: the Back hook (`input_xinput_update_gamepad` calls `x360_port_menu_input` after every
  `XInputGetState`; the menu takes the controllers while it shows), the console's profiles, no clipboard or window.
- `src/x360_port_config.cpp`: the settings, read from and written back to `game:\halo3_x360.ini` under their HALO3_*
  names (bindings as `HALO3_BIND_<action>`). Xenia mounts `game:` read-only, so saving fails there (error 5, logged);
  the console's HDD folder should take it (not yet tried).
- Not yet: the keyboard and mouse themselves (the settings are kept, nothing reads a USB keyboard or mouse yet),
  joining from a lobby code or invite (needs our own `XInviteGetAcceptedInfo`), copying a lobby code (no clipboard: it
  shows on its page).

## Signing in on the console, 2026-11-30

- `halo3_x360.ini` names the server (`HALO3_LIVE_SERVER=http://slopboxlive.com`): the port menu then offers "Sign in
  to SlopBox Live", and the first sign-in with a gamertag registers it (`POST /xlive/v1/accounts`; the token is kept
  in `game:\live_account.json`).
- A profile signed in to SlopBox Live reads as signed in to Live with every privilege (`src/x360_live_identity.cpp`:
  our `XUserGetSigninState` / `XUserCheckPrivilege` over XAM's own), so the game's online menus open. Sessions
  (step 3) are still the console's own Live library, so an online game does not start yet.
- On the owner's network the console's DNS answered `slopboxlive.com` with a LAN address (the PC's), and account
  creation got 404s. `HALO3_LIVE_ADDRESS=<IPv4>` skips the lookup for the server's name (the Host header stays the
  name).
- The service answers its account calls (`POST /xlive/v1/accounts`) with 404 over plain http, so the console now speaks
  TLS: BearSSL 0.6 (`third_party/bearssl`, MIT; `tools/build_bearssl.sh` builds `build/bearssl/bearssl.lib`) behind
  `live_host_tls_*` in `src/x360_tls.cpp`. The server's chain is checked against `src/x360_tls_roots.h` (12 common
  public roots, exported from a Windows root store) on the console's own clock; the seed is `XeCryptRandom`. The ini
  is `HALO3_LIVE_SERVER=https://slopboxlive.com`.
- Console plugins that redirect name lookups (an Xbox Live "hider" such as BladeLivePatch) break sign-in: see
  [COMPATIBILITY.md](COMPATIBILITY.md). The game itself never contacts Microsoft's Xbox Live (`XNetServerToInAddr` and
  `XNetQosServiceLookup` refuse; Microsoft's names are not looked up).

## The matchmaking lobby, 2026-12-07 (Xenia)

Sign-in works end to end in Xenia: the console's TLS, account creation (`201`), relay ticket, title server list and the
invite poll (Xenia's own `halo3_x360.ini` needs `HALO3_LIVE_ADDRESS`, since Xenia's `XNetDnsLookup` answers 0.0.0.0, and
`HALO3_DATA=cache:`, since its `game:` is read-only). For the lobby to count the profile as a Live member, two more
answers come from SlopBox Live:

- `XUserGetSigninInfo` (`src/x360_live_identity.cpp`): the LIVE_ENABLED flag, the signed-in-to-Live state, the
  account's XUID as the online one, and its gamertag. The game's `overlapped_get_signin_info` called
  `XamUserGetSigninInfo` directly; a unit edit routes it through ours.
- The Live connection notice: the game sets its "connected" flag only on the system's `XN_LIVE_CONNECTIONCHANGED`,
  which an offline profile never gets. A unit edit in `user_interface_messages.cpp` also asks
  `x360_live_connection_event` on each pass over the notifications, which says "connected" while a user is on SlopBox
  Live (again every 64 passes, since a transport restart clears the flag).

The lobby then reads "Network: SlopBox Live" and shows the account's gamertag.

### Playlists and stats (later the same day)

The lobby now loads its playlists and reads "Ready" (playlist Lone Wolves, the population and gamers online from the
server). Five pieces, all in Xenia only:

- **Title servers.** The game's LSP search (`online_lsp_xenon.cpp`) calls `x360_title_server_create_enumerator` and
  `x360_title_server_enumerate` (unit edit; `src/x360_live_identity.cpp`) in place of `XTitleServerCreateEnumerator`
  and `XEnumerate`: on SlopBox Live, the list live.c fetched at sign-in, as the PC fills it; otherwise the system's calls.
- **Their addresses.** `XNetServerToInAddr` gives live.c's secure address (`port_live_server_to_inaddr`) to a user on
  SlopBox Live, and still refuses otherwise. The game's TCP to that address already went through upstream's
  `winsock_offline.cpp` (compiled for the console), which opens a plain connection to the real server (port 80).
- **Receives in Xenia.** Xenia answers a non-blocking receive with nothing yet as a failure with error 0 or 997
  (`ERROR_IO_PENDING`) instead of `WSAEWOULDBLOCK`. `live_host_tcp_recv` now checks for waiting data in that case:
  none is "would block", some is read again. Without it `dynamic_hopper_statistics.bin` failed on its first try.
- **Player stats.** The lobby waits for each player's leaderboard views. `online_statistics_xenon.cpp` calls
  `x360_user_read_stats` (unit edit; `src/x360_live_stats.cpp`), which reads them from SlopBox Live
  (`POST /xlive/v1/titles/4D5307E6/stats/read`) as the PC's `XUserReadStats` does, on live.c's worker. Without it the
  lobby stopped at error 3, `player_stats_unavailable`.
- **Diagnostics** (only with `HALO3_LIVE_LOG=1`): each title-server request and status line, with every send, receive,
  close and error on that socket (`x360: live: title server <socket> ...`), and the lobby's start status and
  `e_session_game_start_error` when they change (`x360: live: lobby start status 7, error 3`).

### Sessions (later the same day)

Start Matchmaking now searches on SlopBox Live (Xenia): the console creates its session on the server
(`POST /xlive/v1/titles/4D5307E6/sessions -> 201`), joins and updates it, shows "Looking for Players" as host, and
searches every few seconds (0 games found while nobody else was searching).

- `src/x360_live_sessions.cpp`: the 13 session calls Halo 3 makes (create, delete, start, end, modify, join and leave
  remote, migrate host, details, arbitration, write stats, search and search by id), for a player signed in to SlopBox
  Live, on live.c's `port_live_session_*` as the PC's `xlive_offline.cpp` does it: the table changes at once, the
  server calls run in order on live.c's worker, an XOVERLAPPED completes when the server answers. With no SlopBox Live
  sign-in, or for a handle the system made, the system's own call runs. (System Link does not use XSession.)
- `shim/x360_xsession.h`, forced into the five units that make those calls (`unit-flags.txt`), renames each
  `XSession*` to its `x360_` version, so the XDK's own declarations declare ours.
- The host address the server gets is upstream `xnet.c`'s XNADDR, already in the PC's byte order, so PCs can read it.
- Xenia's `XeCryptRandom` fills its buffer with 0xFD: every emulated console made session id `8dfdfdfdfdfdfdfd`.
  `port_host_random` (`src/x360_lan.cpp`) now mixes in the clock and a counter (splitmix64).

Next: a match against a PC. Start a Lone Wolves search on the PC while the console searches (or the reverse); one
should find the other's session, join through live.c's punching and relay, and start the game. Not yet tried, and
not yet run on a real console.

### The account file on the console's disk (2026-12-07)

The console's disk (FATX) takes file names of at most 42 characters. live.c's per-profile account file is
`live_account.<profile>.<16 hex>.json` (47 characters for "jingledingle"), so on hardware it could never be saved or
read; Xenia keeps files on the PC's disk and never showed it. `console_path` (`src/x360_live_host.cpp`) shortens such a
name's `live_account.` prefix to `la.`: `la.jingledingle.82E6B041B1844719.json`. To use a PC's SlopBox Live account on
the console, copy the PC's `%LOCALAPPDATA%\halo3\live_account.<profile>.<hex>.json` to the game folder under the `la.`
name (the hex is the same when the console profile has the same name and the server is the same). One account can
only be signed in on one machine at a time.
