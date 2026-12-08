#!/bin/bash
# Link the compiled units (build/obj) into build/out/default.xex.
#   1. trial link, forced past undefined symbols, to list them (build/link/trial.log, halo3.map)
#   2. tools/gen.py defines them from the retail image (build/link/gen: fill.obj, manifest.tsv, notes.txt)
#   3. final link with nothing undefined (build/link/pass2.exe)
#   4. tools/verify.py checks the generated data, pointers and stubs in the linked image
#   5. imagexex packages it (title id 4D5307E6)
# Needs retail/default.pe, from the owner's disc (never committed):
#   python -I tools/xiso.py get <Halo 3 iso> default.xex retail/default.xex
#   python -I tools/xex2pe.py retail/default.xex retail/default.pe
set -e
export MSYS_NO_PATHCONV=1
ROOT="$(cd "$(dirname "$0")" && pwd -W)"
BUILD="${X360_BUILD:-$ROOT/build}"
XDK="${XDK_DIR:-E:/xdk360/XDK}"
TP="$XDK/techpreview/jul12compiler"
PATH="$(cygpath -u "$XDK/bin/win32"):$PATH"
PY="${PYTHON:-python} -I"
L="$BUILD/link"
mkdir -p "$L" "$BUILD/out"
[ -f "$ROOT/retail/default.pe" ] || { echo "link.sh: retail/default.pe is missing (see the header of this script)"; exit 1; }

cd "$BUILD"
ls obj/*.obj xobj/*.obj 2>/dev/null | sed 's#^#"#; s#$#"#' > link/objs.rsp
SDK_LIBS="$(grep -v '^#' "$ROOT/libs.txt" | tr '\n' ' ')"
: > link/all-libs.txt
for l in libcmt.lib libcpmt.lib oldnames.lib; do echo "$TP/lib/xbox/$l" >> link/all-libs.txt; done
for l in $SDK_LIBS; do echo "$XDK/lib/xbox/$l" >> link/all-libs.txt; done
echo "$BUILD/bearssl/bearssl.lib" >> link/all-libs.txt
LIBS="libcmt.lib libcpmt.lib oldnames.lib $SDK_LIBS bearssl.lib"   # BearSSL: tools/build_bearssl.sh (the path has blanks: /LIBPATH below)
COMMON=(/NOLOGO /MACHINE:PPCBE /SUBSYSTEM:XBOX /STACK:0xA0000 /OPT:REF /OPT:ICF /XEX:NO "/LIBPATH:$TP/lib/xbox" "/LIBPATH:$XDK/lib/xbox" "/LIBPATH:$BUILD/bearssl")

"$TP/bin/win32/cl.exe" /nologo /c /O1 /TC /D_XBOX /DNDEBUG /I "$TP/include/xbox" /I "$XDK/include/xbox" \
  "/Fo$L/x360_runtime.obj" "$ROOT/tools/x360_runtime.c" > link/runtime.log 2>&1 || { cat link/runtime.log; exit 1; }

echo "== 1. trial link"
"$TP/bin/win32/link.exe" "${COMMON[@]}" /FORCE "/MAP:$L/halo3.map" "/OUT:$L/halo3.exe" \
  @link/objs.rsp link/x360_runtime.obj $LIBS > link/trial.log 2>&1 || true
echo "   $(grep -E 'LNK2019|LNK2001' link/trial.log | grep -oE 'unresolved external symbol ("[^"]*" \(\S+\)|\S+)' | sort -u | wc -l) undefined symbols"

echo "== 2. generate, 3. final link"
# fill.obj carries the retail image's data and has to land on the retail addresses. It is first on the command line
# so that its .rdata and .data contributions are the first of their sections; tools/pads.py checks where they landed
# and corrects the padding (kept in link/gen/pads.txt, so normally the first link is already right).
# the libraries' read-only data goes behind the retail copy as well (patched copies in link/libs, found first)
CONFIG="${X360_CONFIG:-portable}"
if [ "$CONFIG" = portable ]; then
  # docs/PORTABLE.md: no retail data image, so nothing to trim and nothing to place
  $PY "$ROOT/tools/gen.py" "$L/trial.log" "$L/halo3.map" "$L/gen"
  "$TP/bin/win32/link.exe" "${COMMON[@]}" /FORCE:MULTIPLE "/MAP:$L/pass2.map" "/OUT:$L/pass2.exe"     link/gen/fill.obj @link/objs.rsp link/x360_runtime.obj $LIBS > link/pass2.log 2>&1 || { grep -E "error" link/pass2.log | head -20; exit 1; }
  if grep -qE "LNK2019|LNK2001" link/pass2.log; then echo "   still undefined:"; grep -E "LNK2019|LNK2001" link/pass2.log | head -20; exit 1; fi
else
$PY "$ROOT/tools/objtrim.py" --libraries "$L/libs" @link/all-libs.txt
for attempt in 1 2 3 4 5 6; do
  $PY "$ROOT/tools/gen.py" "$L/trial.log" "$L/halo3.map" "$L/gen"
  # the units' own definitions of what the retail copy provides are taken out (tools/objtrim.py)
  $PY "$ROOT/tools/objtrim.py" "$L/gen/externalize.txt" "$L/tobj" "$L/objs2.rsp" @link/objs.rsp
  "$TP/bin/win32/link.exe" "/LIBPATH:$L/libs" "${COMMON[@]}" /FORCE:MULTIPLE /MERGE:.urdat=.data "/MAP:$L/pass2.map" "/OUT:$L/pass2.exe"     link/gen/fill.obj @link/objs2.rsp link/x360_runtime.obj $LIBS > link/pass2.log 2>&1 || { grep -E "error" link/pass2.log | head -20; exit 1; }
  if grep -qE "LNK2019|LNK2001" link/pass2.log; then echo "   still undefined:"; grep -E "LNK2019|LNK2001" link/pass2.log | head -20; exit 1; fi
  set +e
  $PY "$ROOT/tools/pads.py" "$L/pass2.map" "$L/gen/anchors.txt" "$L/gen/pads.txt"
  placed=$?
  set -e
  [ "$placed" = 0 ] && break
  [ "$placed" = 2 ] || exit 1
  [ "$attempt" = 6 ] && { echo "   the retail data copy did not settle on its addresses"; exit 1; }
done
fi
echo "   0 undefined, $(grep -c LNK4006 link/pass2.log) duplicate definitions (first one kept)"

echo "== 4. verify"
$PY "$ROOT/tools/verify.py" "$L/pass2.exe" "$L/pass2.map" "$L/gen/checks.tsv"

echo "== 5. package"
printf '%s\n' '<?xml version="1.0"?>' '<xex>' '  <titleid id="0x4D5307E6"/>' '</xex>' > link/xex.xml
rm -f out/default.xex
# The retail XEX carries resource sections the game asks for by name at start-up (its SPA data and the Waves effect
# presets). They are the user's own game data: taken from the unpacked retail image, never stored in this repository.
# X360_RETAIL_RESOURCES=0 leaves them out: the distributable build, which the installer pairs with the files it copies
# out of the owner's own default.xex (game:\x360\res, read by src/x360_resources.cpp). Dev builds keep them.
SECTIONS=()
if [ "${X360_RETAIL_RESOURCES:-1}" = 1 ]; then
  while IFS= read -r line; do SECTIONS+=("/XEXSECTION:$line"); done < <($PY "$ROOT/tools/retail_resources.py" "$ROOT/retail/default.pe" "$BUILD/res" | tr -d '\015')
fi
"$XDK/bin/win32/imagexex.exe" "/IN:$L/pass2.exe" "/OUT:$BUILD/out/default.xex" "/CONFIG:$L/xex.xml" "${SECTIONS[@]}" > link/imagexex.log 2>&1 || { cat link/imagexex.log; exit 1; }
echo "resource sections: ${#SECTIONS[@]}"
ls -la out/default.xex

# The numbers docs/BASELINE.txt records, so an upstream update can be compared against the last known state.
{ echo "upstream $(git -C "$ROOT/upstream" rev-parse --short HEAD)"
  grep -E '^(OK|SKIP|FAIL)' results.txt | cut -d' ' -f1 | sort | uniq -c | awk '{print "units " $2 " " $1}'
  echo "undefined $(grep -E 'LNK2019|LNK2001' link/trial.log | grep -oE 'unresolved external symbol ("[^"]*" \(\S+\)|\S+)' | sort -u | wc -l)"
  tail -n +2 link/gen/manifest.tsv | cut -f1 | sort | uniq -c | awk '{print "generated " $2 " " $1}'
  echo "dropped-pointers $(grep -c 'pointer left null' link/gen/notes.txt || true)"
} > "$BUILD/summary.txt"
