#!/bin/bash
# Build the Xbox 360 XEX from upstream/ plus this overlay.
#   build.sh            prepare, compile every unit, link, verify, package -> build/out/default.xex
#   build.sh compile    stop after compiling
#   FORCE=1 build.sh    recompile every unit (needed after a header change: there is no header dependency tracking)
# Environment: XDK_DIR (default E:/xdk360/XDK), JOBS (default: all cores), PYTHON (default python).
set -e
ROOT="$(cd "$(dirname "$0")" && pwd -W)"
BUILD="${X360_BUILD:-$ROOT/build}"
PY="${PYTHON:-python} -I"
mkdir -p "$BUILD/obj" "$BUILD/log" "$BUILD/link" "$BUILD/out"
[ -f "$ROOT/upstream/README.md" ] || { echo "build.sh: upstream/ is empty: run  git submodule update --init"; exit 1; }

$PY "$ROOT/tools/prepare.py"

cd "$ROOT/upstream"
find tu -name '*.cpp' | sort > "$BUILD/units.txt"
# objects of units that upstream removed or renamed
for obj in "$BUILD"/obj/*.obj; do
  [ -e "$obj" ] || continue
  unit="tu/$(basename "$obj" .obj | sed 's#__#/#').cpp"
  grep -qxF "$unit" "$BUILD/units.txt" || rm -f "$obj" "$obj.recipe"
done
xargs -P "${JOBS:-$(nproc)}" -I{} bash "$ROOT/compile-unit.sh" {} < "$BUILD/units.txt" > "$BUILD/results.txt" 2>&1 || true
ok=$(grep -c '^OK' "$BUILD/results.txt" || true)
skip=$(grep -c '^SKIP' "$BUILD/results.txt" || true)
fail=$(grep -c '^FAIL' "$BUILD/results.txt" || true)
echo "compile: $ok ok, $skip skipped, $fail failed (of $(wc -l < "$BUILD/units.txt") units)"
if [ "$fail" != 0 ]; then
  grep '^FAIL' "$BUILD/results.txt" | sed 's#^FAIL ##' | while read -r u; do
    l="$BUILD/log/$(echo "$u" | sed 's#^tu/##; s#/#__#g; s#\.cpp$##').log"
    echo "  $u: $(grep -m1 error "$l" | sed -E 's/ : (fatal )?error /: /' | cut -c1-160)"
  done
  exit 1
fi

# Upstream port/ sources compiled as they are (upstream-sources.txt), into build/xobj.
export MSYS_NO_PATHCONV=1
XDK="${XDK_DIR:-E:/xdk360/XDK}"
TP="$XDK/techpreview/jul12compiler"
mkdir -p "$BUILD/xobj"
rm -f "$BUILD"/xobj/*.obj
grep -v '^#' "$ROOT/upstream-sources.txt" | tr -d '' | while IFS='|' read -r src flags; do
  [ -n "$src" ] || continue
  name="$(echo "$src" | sed 's#/#__#g; s#\.[a-z]*$##')"
  "$TP/bin/win32/cl.exe" /nologo /c $flags /D_XBOX /DXBOX /DNDEBUG /I "$ROOT/shim" /I "$BUILD/shim-upstream"     /I include /I metadata/judge-inputs /I "$TP/include/xbox" /I "$XDK/include/xbox"     "/Fo$BUILD/xobj/$name.obj" "$src" > "$BUILD/log/x__$name.log" 2>&1 || { echo "FAILED $src"; cat "$BUILD/log/x__$name.log"; exit 1; }
done
echo "upstream sources: $(ls "$BUILD"/xobj/*.obj 2>/dev/null | wc -l) compiled"
[ "$1" = compile ] && exit 0
bash "$ROOT/link.sh"
