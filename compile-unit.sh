#!/bin/bash
# Compile one upstream unit (tu/...cpp) for Xbox 360 with the XDK's jul12 compiler.
#   compile-unit.sh <path relative to upstream/>
# build/override/<path> (made by tools/prepare.py from unit-edits.json) replaces the upstream file;
# unit-flags.txt adds flags (unit|flags); skip-units.txt leaves units out.
# Output: build/obj/<unit>.obj and build/log/<unit>.log; prints OK, FAIL or SKIP and the unit.
export MSYS_NO_PATHCONV=1
ROOT="$(cd "$(dirname "$0")" && pwd -W)"
BUILD="${X360_BUILD:-$ROOT/build}"
REPO="${HALO3_REPO:-$ROOT/upstream}"
XDK="${XDK_DIR:-E:/xdk360/XDK}"
TP="$XDK/techpreview/jul12compiler"
unit="$1"
name="$(echo "$unit" | sed 's#^tu/##; s#/#__#g; s#\.cpp$##')"
obj="$BUILD/obj/$name.obj"
log="$BUILD/log/$name.log"
if grep -qxF "$unit" "$ROOT/skip-units.txt" 2>/dev/null; then rm -f "$obj"; echo "SKIP $unit"; exit 0; fi
src="$REPO/$unit"
[ -f "$BUILD/override/$unit" ] && src="$BUILD/override/$unit"
flags="$(grep -m1 '^// @flags' "$src" | sed 's#^// @flags ##; s#\r$##')"
extra="$(grep -F "$unit|" "$ROOT/unit-flags.txt" 2>/dev/null | head -1 | cut -d'|' -f2- | tr -d '\r')"
# The portable configuration (docs/PORTABLE.md) gives every unit the clang built-ins its portable branches use.
[ "${X360_CONFIG:-portable}" = portable ] && extra="$extra /FIx360_clang_compat.h"
recipe="$flags $extra"
# build.sh has already decided (tools/stale_units.py, which also checks the headers in <obj>.deps): X360_STALE_CHECKED.
if [ -z "$X360_STALE_CHECKED" ] && [ -f "$obj" ] && [ "$obj" -nt "$src" ] && [ "$(cat "$obj.recipe" 2>/dev/null)" = "$recipe" ] && [ -z "$FORCE" ]; then
  echo "OK $unit"; exit 0
fi
rm -f "$obj" "$obj.deps"
cd "$REPO" || exit 1
"$TP/bin/win32/cl.exe" /nologo /c /showIncludes $flags $extra /D_XBOX /DXBOX /DNDEBUG \
  /I "$ROOT/shim" /I "$BUILD/shim-upstream" /I "$BUILD/override/include" /I include /I metadata/judge-inputs /I "$(dirname "$unit")" \
  /I "$TP/include/xbox" /I "$XDK/include/xbox" \
  "/Fo$obj" "$src" > "$log" 2>&1
# The headers the unit read (cl /showIncludes), for tools/stale_units.py; kept out of the log.
grep -a '^Note: including file:' "$log" | sed 's/^Note: including file: *//; s/\r$//' | sort -u > "$log.deps"
grep -av '^Note: including file:' "$log" > "$log.tmp"; mv -f "$log.tmp" "$log"
if [ -f "$obj" ]; then printf '%s' "$recipe" > "$obj.recipe"; mv -f "$log.deps" "$obj.deps"; echo "OK $unit"; else rm -f "$log.deps"; echo "FAIL $unit"; fi
