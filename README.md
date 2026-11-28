# halo3-x360

An Xbox 360 build of the open-source Halo 3 port [summers-aaron/halo-3](https://github.com/summers-aaron/halo-3).
The goal is the open-source game running on a real (RGH/JTAG or dev kit) Xbox 360, so a console can play with the PC
builds over LAN or the project's own server, without Xbox Live.

**Status: links and packages a XEX; never run.** See [docs/STATUS.md](docs/STATUS.md).

This repository is an overlay. `upstream/` is the original project as a git submodule, pinned to the commit the
overlay was last built against, and nothing in it is edited. Everything the 360 needs lives here, so taking new
upstream work is a submodule bump and a rebuild ([docs/UPSTREAM.md](docs/UPSTREAM.md)).

No game files are in this repository. `retail/` (the owner's unpacked `default.xex`) and `build/` are ignored.

## Layout

| Path | What it is |
| --- | --- |
| `upstream/` | summers-aaron/halo-3 (submodule). `tu/` is the game source the 360 build compiles. |
| `build.sh`, `compile-unit.sh`, `link.sh` | The build: prepare, compile, link, verify, package. |
| `update-upstream.sh` | Moves the submodule and reports what no longer fits. |
| `unit-edits.json` | Text edits applied to copies of upstream files, each with its reason and an expected match count. |
| `enabled-guards.txt` | PC-only guards in the game source that this build switches on, and the ones it tried and rejected. |
| `unit-flags.txt`, `skip-units.txt` | Per-unit compiler flags; units the installed XDK libraries replace. |
| `upstream-headers.txt` | Upstream headers copied into the include path at build time. |
| `upstream-sources.txt` | Upstream `port/sdk` sources compiled for the console as they are. |
| `joined-symbols.txt` | Blocks of storage that carry more than one name. |
| `aliases.txt` | XDK functions the game source knows under another name. |
| `src/` | Code written for this build: the console host layer, the LAN host, settings, two game functions. |
| `shim/` | Headers written for this build. |
| `libs.txt` | The XDK libraries the link uses. |
| `tools/` | Link-step tools (Python) and the stub runtime. |
| `docs/` | Status, the change list, the upstream procedure, the baseline numbers. |

## Requirements

- Windows with Git Bash and Python 3 with the `cryptography` package.
- An Xbox 360 XDK (`XDK_DIR`, default `E:/xdk360/XDK`) that has the `techpreview/jul12compiler` compiler set.
- Your own Halo 3 disc image (title ID 4D5307E6).

## Build

```bash
git submodule update --init
python -I tools/xiso.py get "<Halo 3.iso>" default.xex retail/default.xex   # once
python -I tools/xex2pe.py retail/default.xex retail/default.pe               # once
bash build.sh                                                                # -> build/out/default.xex
```

`FORCE=1 bash build.sh` recompiles everything; do that after changing a header, since units are only rebuilt when
their own source or flags change.
