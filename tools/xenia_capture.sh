#!/bin/bash
# Run a XEX in the frame-capturing Xenia (E:/Emulators/XeniaDev, built from E:/src/xenia-canary with
# E:/src/xenia-canary-patches/capture.py) and keep a PNG of the guest output every INTERVAL seconds.
#   xenia_capture.sh <xex name in the game folder> <seconds> <capture folder> [interval]
ROOT="$(cd "$(dirname "$0")/.." && pwd -W)"
XENIA_DIR="${XENIA_DEV_DIR:-E:/Emulators/XeniaDev}"
GAME_DIR="${GAME_DIR:-D:/Local Halos/h3game}"
name="$1"; secs="${2:-60}"; out="$3"; interval="${4:-5}"
[ "$name" = halo3_x360.xex ] && cp "$ROOT/build/out/default.xex" "$GAME_DIR/halo3_x360.xex"
rm -rf "$out"; mkdir -p "$out"
cd "$XENIA_DIR" || exit 1
rm -f xenia.log
./xenia_canary.exe --log_level=${XENIA_LOG_LEVEL:-2} --capture_frames_dir="$(cygpath -w "$out")" \
  --capture_frames_interval=$interval ${XENIA_FLAGS:-} "$(cygpath -w "$GAME_DIR/$name")" > /dev/null 2>&1 &
pid=$!
sleep "$secs"
taskkill //F //IM xenia_canary.exe > /dev/null 2>&1
wait $pid 2>/dev/null
cp xenia.log "$out/xenia.log" 2>/dev/null
echo "captured: $(ls "$out"/*.png 2>/dev/null | wc -l) frames in $out"
