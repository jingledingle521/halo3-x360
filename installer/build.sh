#!/bin/bash
# Build the installer XEX: build/installer/halo3_installer.xex, carrying the distributable game executable.
#   installer/build.sh [game xex]
# The game XEX it carries must not contain anything of the retail game: by default this links one with
# X360_RETAIL_RESOURCES=0 (link.sh) into build/installer/game.xex; pass a path to carry another.
set -e
export MSYS_NO_PATHCONV=1
ROOT="$(cd "$(dirname "$0")/.." && pwd -W)"
OUT="$ROOT/build/installer"
XDK="${XDK_DIR:-E:/xdk360/XDK}"
TP="$XDK/techpreview/jul12compiler"
PY="${PYTHON:-python}"
mkdir -p "$OUT"

GAME="$1"
if [ -z "$GAME" ]; then
  echo "== the distributable game executable (no retail resources)"
  (cd "$ROOT" && X360_RETAIL_RESOURCES=0 bash link.sh > "$OUT/game-link.log" 2>&1) || { tail -20 "$OUT/game-link.log"; exit 1; }
  cp "$ROOT/build/out/default.xex" "$OUT/game.xex"
  # put the dev build (with the retail resources) back where the test scripts expect it
  (cd "$ROOT" && bash link.sh > "$OUT/dev-link.log" 2>&1) || { tail -20 "$OUT/dev-link.log"; exit 1; }
  GAME="$OUT/game.xex"
fi

echo "== font and shaders"
$PY "$ROOT/installer/font_gen.py" "$OUT/font.h" 18
"$XDK/bin/win32/fxc.exe" /nologo /T vs_3_0 /E vs_main /Fh "$OUT/vs.h" /Vn g_vertex_shader "$ROOT/installer/shaders.hlsl" > "$OUT/fxc.log"
"$XDK/bin/win32/fxc.exe" /nologo /T ps_3_0 /E ps_main /Fh "$OUT/ps.h" /Vn g_pixel_shader "$ROOT/installer/shaders.hlsl" >> "$OUT/fxc.log"

echo "== compile and link"
"$TP/bin/win32/cl.exe" /nologo /c /O2 /EHsc /D_XBOX /DXBOX /DNDEBUG /I "$OUT" /I "$ROOT/installer" \
  /I "$TP/include/xbox" /I "$XDK/include/xbox" "/Fo$OUT/installer.obj" "$ROOT/installer/installer.cpp" > "$OUT/cl.log" 2>&1 \
  || { cat "$OUT/cl.log"; exit 1; }
"$TP/bin/win32/link.exe" /nologo "/OUT:$OUT/installer.exe" "/LIBPATH:$TP/lib/xbox" "/LIBPATH:$XDK/lib/xbox" \
  "$OUT/installer.obj" xapilib.lib d3d9.lib xgraphics.lib xboxkrnl.lib xinput2.lib xnet.lib libcmt.lib \
  /SUBSYSTEM:XBOX /XEX:NO > "$OUT/link.log" 2>&1 || { cat "$OUT/link.log"; exit 1; }

echo "== package"
printf '%s\n' '<?xml version="1.0"?>' '<xex>' '  <titleid id="0x48334F49"/>' '</xex>' > "$OUT/xex.xml"
"$XDK/bin/win32/imagexex.exe" "/IN:$OUT/installer.exe" "/OUT:$OUT/halo3_installer.xex" "/CONFIG:$OUT/xex.xml" \
  "/XEXSECTION:h3game=$GAME" > "$OUT/imagexex.log" 2>&1 || { cat "$OUT/imagexex.log"; exit 1; }
ls -la "$OUT/halo3_installer.xex"
