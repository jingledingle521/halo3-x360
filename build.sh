#!/bin/bash
# Build the Xbox 360 XEX from upstream/ plus this overlay.
#   build.sh            prepare, compile every unit, link, verify, package -> build/out/default.xex
#   build.sh compile    stop after compiling
#   FORCE=1 build.sh    recompile every unit (headers are tracked: a unit rebuilds when a header it read changed)
# Environment: XDK_DIR (default E:/xdk360/XDK), JOBS (default: all cores), PYTHON (default python).
set -e
export MSYS_NO_PATHCONV=1
ROOT="$(cd "$(dirname "$0")" && pwd -W)"
BUILD="${X360_BUILD:-$ROOT/build}"
XDK="${XDK_DIR:-E:/xdk360/XDK}"
TP="$XDK/techpreview/jul12compiler"
PY="${PYTHON:-python} -I"
mkdir -p "$BUILD/obj" "$BUILD/log" "$BUILD/link" "$BUILD/out" "$BUILD/xobj" "$BUILD/xsrc"
[ -f "$ROOT/upstream/README.md" ] || { echo "build.sh: upstream/ is empty: run  git submodule update --init"; exit 1; }

$PY "$ROOT/tools/prepare.py"

# ---- the game: upstream/tu ----
cd "$ROOT/upstream"
find tu -name '*.cpp' | sort > "$BUILD/units.txt"
# Which objects are up to date is decided in one process (tools/stale_units.py, compile-unit.sh's rule); only the stale
# units go through compile-unit.sh.
$PY "$ROOT/tools/stale_units.py" "$BUILD/units.txt" "$BUILD/results.txt" "$BUILD/stale.txt"
X360_STALE_CHECKED=1 xargs -P "${JOBS:-$(nproc)}" -I{} bash "$ROOT/compile-unit.sh" {} < "$BUILD/stale.txt" >> "$BUILD/results.txt" 2>&1 || true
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

# ---- upstream port/ sources compiled as they are (upstream-sources.txt), and this overlay's own (src/) ----
# Everything is compiled as C++ (this compiler's C is C89). A .c source is read inside extern "C", so what it defines
# keeps the C names its callers use.
[ -n "$FORCE" ] && rm -f "$BUILD"/xobj/*.obj
: > "$BUILD/xobj.list"
SHIM_NEWEST="$(ls -t "$ROOT"/shim/*.h | head -1)"
compile_extra() {  # <source relative to upstream/ or absolute> <flags>
  local src="$1" flags="$2" name input real
  name="$(echo "$src" | sed 's#^.*/halo3-x360/##; s#[/:]#__#g; s#\.[a-z]*$##')"
  echo "$name.obj" >> "$BUILD/xobj.list"
  input="$src"
  [ -f "$BUILD/override/$src" ] && input="$BUILD/override/$src"
  real="$input"
  case "$real" in [A-Za-z]:*) ;; *) real="$ROOT/upstream/$real";; esac
  # Up to date: the object is newer than its source and than shim/'s headers (the compat header is force-included),
  # and was built with the same flags. Other headers are not tracked for these few sources: FORCE=1 after changing one.
  if [ -z "$FORCE" ] && [ "$BUILD/xobj/$name.obj" -nt "$real" ] && [ "$BUILD/xobj/$name.obj" -nt "$SHIM_NEWEST" ] \
     && [ "$(cat "$BUILD/xobj/$name.obj.recipe" 2>/dev/null)" = "$flags" ]; then
    return 0
  fi
  rm -f "$BUILD/xobj/$name.obj"
  case "$src" in
    *.c) input="$real"
         printf 'extern "C" {\n#include "%s"\n}\n' "$input" > "$BUILD/xsrc/$name.cpp"
         input="$BUILD/xsrc/$name.cpp";;
  esac
  "$TP/bin/win32/cl.exe" /nologo /c $flags /D_XBOX /DXBOX /DNDEBUG /I "$ROOT/shim" /I "$BUILD/shim-upstream" \
    /I . /I "$BUILD/override/include" /I include /I metadata/judge-inputs /I port/sdk /I "$(dirname "$src")" /I "$TP/include/xbox" /I "$XDK/include/xbox" \
    "/Fo$BUILD/xobj/$name.obj" "$input" > "$BUILD/log/x__$name.log" 2>&1 || { echo "FAILED $src"; grep -m8 error "$BUILD/log/x__$name.log"; return 1; }
  printf '%s' "$flags" > "$BUILD/xobj/$name.obj.recipe"
}
HOST_FLAGS='/TP /O2 /FIx360_clang_compat.h /FIport/sdk/runtime/port_abi.h'
while IFS='|' read -r src flags; do
  [ -n "$src" ] || continue
  compile_extra "$src" "$flags"
done < <(grep -v '^#' "$ROOT/upstream-sources.txt" | tr -d '\r')
for src in "$ROOT"/src/*.cpp; do
  [ -e "$src" ] || continue
  compile_extra "$src" "$HOST_FLAGS"
done
# objects of extra sources no longer in the lists
for obj in "$BUILD"/xobj/*.obj; do
  [ -e "$obj" ] || continue
  grep -qxF "$(basename "$obj")" "$BUILD/xobj.list" || rm -f "$obj" "$obj.recipe"
done
echo "extra sources: $(ls "$BUILD"/xobj/*.obj 2>/dev/null | wc -l) up to date"

# ---- BearSSL, the console's TLS (third_party/bearssl -> build/bearssl/bearssl.lib) ----
bash "$ROOT/tools/build_bearssl.sh"

[ "$1" = compile ] && exit 0
bash "$ROOT/link.sh"
