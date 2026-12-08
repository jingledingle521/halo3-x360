# halo3-x360

**The open-source Halo 3 port, built back for the Xbox 360, and playing with the PC.**

This is an Xbox 360 build of [summers-aaron/halo-3](https://github.com/summers-aaron/halo-3), the open-source Halo 3
port. It compiles that project's game source with the Xbox 360 XDK and packages it as a XEX for a modded (RGH/JTAG)
console or a dev kit. The goal is one game across both platforms: a console and a PC in the same lobby, on the same
network or the same online service, with no Xbox Live involved.

> **Status:** the game runs in Xenia (menus, campaign and multiplayer maps, System Link with the PC build, SlopBox
> Live sign-in and the matchmaking lobby). Real-console runs are in progress. See [docs/RUNNING.md](docs/RUNNING.md)
> and [docs/STATUS.md](docs/STATUS.md) for exactly what has been seen where.
>
> **Installing on a console:** [docs/INSTALL.md](docs/INSTALL.md).

## Cross-play with the PC

Cross-play is the point of this build. The PC port is not modified to talk to the console: the console speaks the
PC's protocol, byte for byte.

- **System Link, both directions.** A console build and the PC build find each other's games and play matches,
  with either one hosting. The console uses upstream's own System Link transport (`lan.c`, `xnet.c`,
  `winsock_offline.cpp`), so its packets are the PC's packets.
- **Little-endian on the wire.** Halo 3's networking sends raw memory in places: addresses, checksums, membership
  images, session parameters, simulation updates. The PC is little-endian and the 360 is big-endian, so every such
  value is kept in the PC's form on the console. Each fix is a small, guarded edit, listed layer by layer in
  [docs/CROSSPLAY.md](docs/CROSSPLAY.md).
- **The same online service.** The console signs in to SlopBox Live (the PC port's online service) with the same
  client code the PC uses (`live.c`), so console and PC players share accounts, friends, invites, playlists and stats.
- **One codebase.** The console compiles the same game source and the same `port/sdk` online layer as the PC.
  Upstream fixes and features arrive with a submodule bump, and both platforms stay on the same version.

## Features

### Online: SlopBox Live on the console
- Sign-in at start-up or from the port menu, with a gamertag per console profile; the account is kept next to the game.
- HTTPS to the service through BearSSL 0.6 (`third_party/bearssl`, MIT), built for PowerPC, with its own root store.
- The game treats a SlopBox Live profile as a Live member: sign-in state, privileges, online XUID, gamertag and the
  Live connection notice all come from the service, so the online menus open as they do on Xbox Live.
- Matchmaking lobby: playlists and title files from the service's title servers, population and players online,
  and each player's skill and experience from the service's stats.
- Game invites through upstream's invite client (the console polls for them while signed in).
- Online sessions: matchmaking searches and hosts on SlopBox Live (a match against a PC is next to try).
- The game never contacts Microsoft's Xbox Live: its service lookups are refused and Microsoft's names are never
  resolved.

### System Link
- On by default; LAN games with other consoles and PCs.
- `HALO3_LAN_PEER` sends broadcasts to a PC on another subnet; logging and tracing switches for diagnosing a network.

### The game
- The whole open-source game code (campaign, multiplayer, Forge, Theater), with retail data copied at build time from
  your own disc. Menus and multiplayer matches have been played in Xenia.
- The port menu (from the main menu) for online sign-in and the build's options; settings in `halo3_x360.ini`.
- Sound through the console's own audio path, Bink video, and the PC port's replacement libraries where the
  original middleware is missing.
- An installer XEX (`installer/`) that sets the game up on the console from your own copy, and imports the
  multiplayer expansion maps from the Halo 3: ODST multiplayer disc. **How to install: [docs/INSTALL.md](docs/INSTALL.md).**

### The build
- **An overlay, never a fork.** `upstream/` is a pinned submodule and nothing in it is edited. Console changes are
  find-and-replace edits on copies (`unit-edits.json`, each with its reason and an expected match count), guard choices
  (`console-branches.txt`) and the code in `src/`.
- **Upstream updates are routine.** `update-upstream.sh` moves the submodule and reports what no longer fits;
  [docs/UPSTREAM.md](docs/UPSTREAM.md) is the procedure, and [docs/BASELINE.txt](docs/BASELINE.txt) the numbers a new
  build is checked against.
- **A checked link.** The linker step generates what the source does not define, and verifies every generated
  pointer, data block and stub in the final image before packaging.

## Layout

| Path | What it is |
| --- | --- |
| `upstream/` | summers-aaron/halo-3 (submodule). `tu/` is the game source the 360 build compiles. |
| `build.sh`, `compile-unit.sh`, `link.sh` | The build: prepare, compile, link, verify, package. |
| `update-upstream.sh` | Moves the submodule and reports what no longer fits. |
| `unit-edits.json` | Text edits applied to copies of upstream files, each with its reason and an expected match count. |
| `console-branches.txt` | PC/console guards in the game source where this build keeps the console's branch. |
| `enabled-guards.txt` | PC-only guards in the game source that this build switches on, and the ones it rejected. |
| `unit-flags.txt`, `skip-units.txt` | Per-unit compiler flags; units the installed XDK libraries replace. |
| `upstream-headers.txt`, `upstream-sources.txt` | Upstream headers and `port/sdk` sources used as they are. |
| `joined-symbols.txt`, `aliases.txt`, `libs.txt` | Link details: shared storage, XDK names, XDK libraries. |
| `src/` | Code written for this build: the console host layer, System Link and SlopBox Live hosts, TLS, identity, stats, the port menu, settings. |
| `shim/` | Headers written for this build. |
| `installer/` | The installer XEX. |
| `third_party/bearssl/` | BearSSL 0.6 (MIT), for HTTPS. |
| `tools/` | Link-step tools (Python), the stub runtime, Xenia remote control, log decoders. |
| `docs/` | Status, running notes, cross-play, online, upstream procedure, compatibility notes, baseline numbers. |

## Requirements

- Windows with Git Bash and Python 3 with the `cryptography` package.
- An Xbox 360 XDK (`XDK_DIR`, default `E:/xdk360/XDK`) that has the `techpreview/jul12compiler` compiler set.
- Your own Halo 3 disc image (title ID 4D5307E6).
- To run it: an RGH/JTAG console or a dev kit (plain network traffic needs XNet security bypassed), or Xenia Canary.

## Build

```bash
git submodule update --init
python -I tools/xiso.py get "<Halo 3.iso>" default.xex retail/default.xex   # once
python -I tools/xex2pe.py retail/default.xex retail/default.pe               # once
bash tools/build_bearssl.sh                                                  # once
bash build.sh                                                                # -> build/out/default.xex
```

`FORCE=1 bash build.sh` recompiles everything; do that after changing a header, since units are only rebuilt when
their own source or flags change.

## Settings

`game:\halo3_x360.ini`, one `NAME=value` per line, with the names upstream reads on the PC. For example:

```ini
HALO3_LIVE_SERVER=https://slopboxlive.com
HALO3_GAMERTAG=YourName
HALO3_LAN_PEER=192.168.1.20
```

Online setup and console plugins known to get in the way are in [docs/ONLINE.md](docs/ONLINE.md) and
[docs/COMPATIBILITY.md](docs/COMPATIBILITY.md).

## Legal

No game files are in this repository. The build reads data from your own copy of Halo 3, and `retail/` and `build/`
are never committed. Halo is a trademark of Microsoft; this is an unofficial fan project, not affiliated with or
endorsed by Microsoft or Bungie.
