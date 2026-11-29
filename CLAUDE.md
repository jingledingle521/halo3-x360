# Halo 3 for Xbox 360 (overlay on upstream/)

- Never edit `upstream/`: game changes go in `unit-edits.json`, `console-branches.txt` and `src/`
  (docs/PORTABLE.md explains the portable configuration).
- Test in Xenia; the console only at the very end, and only when the owner asks.
- **Debugging and rebuilding: read docs/DEBUG-LOOP.md first.** It covers the 65-second incremental build, probes
  (`x360_probe` / `x360_probe_f` through unit-edits.json, ini switches), the frame-capturing and draw-logging Xenia
  in `E:\Emulators\XeniaDev`, and comparing a frame's draws with retail.
- `bash build.sh` rebuilds incrementally; `FORCE=1 bash build.sh` after a header change.
- Edit JSON and Python with the Write tool and script files, not bash heredocs (they mangle `\n`).
- docs/RUNNING.md: what running the build has shown so far and what is open.
