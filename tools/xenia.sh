#!/bin/bash
# Run the built XEX in Xenia for a while and show what the log says.
#   xenia.sh [seconds] [xex name inside the game folder]
# XENIA_DIR (default E:/Emulators/Xenia) holds xenia_canary.exe in portable mode; GAME_DIR (default D:/Local Halos/h3game)
# holds the disc's files (tools/extract.py) and gets the built executable as halo3_x360.xex.
ROOT="$(cd "$(dirname "$0")/.." && pwd -W)"
XENIA_DIR="${XENIA_DIR:-E:/Emulators/Xenia}"
GAME_DIR="${GAME_DIR:-D:/Local Halos/h3game}"
secs="${1:-40}"
name="${2:-halo3_x360.xex}"
[ "$name" = halo3_x360.xex ] && cp "$ROOT/build/out/default.xex" "$GAME_DIR/halo3_x360.xex"
cd "$XENIA_DIR" || exit 1
rm -f xenia.log
./xenia_canary.exe ${XENIA_FLAGS:-} --log_level=${XENIA_LOG_LEVEL:-3} "$(cygpath -w "$GAME_DIR/$name")" > /dev/null 2>&1 &
pid=$!
sleep "$secs"
taskkill //F //IM xenia_canary.exe > /dev/null 2>&1
wait $pid 2>/dev/null
mkdir -p "$ROOT/build/run"
cp xenia.log "$ROOT/build/run/xenia.log" 2>/dev/null
echo "log: $(wc -l < "$ROOT/build/run/xenia.log") lines"
