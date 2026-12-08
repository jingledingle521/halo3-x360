#!/bin/bash
# BearSSL (third_party/bearssl, 0.6, MIT) for the console's TLS (src/x360_tls.cpp): every source compiled as C into
# build/bearssl/bearssl.lib, so the link takes only the members the client uses.
#   - inline: this compiler's C is C89 (__inline)
#   - no system RNG or clock: the console seeds the generator (XNetRandom) and sets the time itself (src/x360_tls.cpp)
#   - no x86 or POWER8 code paths
# A source rebuilds when it is newer than its object, or when any BearSSL header is.
set -e
export MSYS_NO_PATHCONV=1
ROOT="$(cd "$(dirname "$0")/.." && pwd -W)"
BUILD="${X360_BUILD:-$ROOT/build}"
XDK="${XDK_DIR:-E:/xdk360/XDK}"
TP="$XDK/techpreview/jul12compiler"
B="$ROOT/third_party/bearssl"
OUT="$BUILD/bearssl"
mkdir -p "$OUT/obj"
FLAGS="/nologo /c /TC /O1 /D_XBOX /DNDEBUG /Dinline=__inline /DBR_USE_WIN32_RAND=0 /DBR_USE_URANDOM=0 \
/DBR_USE_GETENTROPY=0 /DBR_USE_WIN32_TIME=0 /DBR_USE_UNIX_TIME=0 /DBR_RDRAND=0 /DBR_AES_X86NI=0 /DBR_SSE2=0 \
/DBR_POWER8=0 /DBR_INT128=0 /DBR_UMUL128=0"
HEADERS_NEWEST="$(ls -t "$B"/inc/*.h "$B"/src/*.h | head -1)"
built=0
while read -r src; do
  obj="$OUT/obj/$(basename "${src%.c}").obj"
  if [ "$obj" -nt "$src" ] && [ "$obj" -nt "$HEADERS_NEWEST" ]; then continue; fi
  "$TP/bin/win32/cl.exe" $FLAGS /I "$B/inc" /I "$B/src" /I "$TP/include/xbox" /I "$XDK/include/xbox" "/Fo$obj" "$src" \
    > "$OUT/last.log" 2>&1 || { echo "bearssl: FAILED $src"; grep -m8 error "$OUT/last.log"; exit 1; }
  built=$((built + 1))
done < <(find "$B/src" -name '*.c' | sort)
if [ "$built" != 0 ] || [ ! -f "$OUT/bearssl.lib" ]; then
  ls "$OUT"/obj/*.obj | sed 's#^#"#; s#$#"#' > "$OUT/objs.rsp"
  "$TP/bin/win32/lib.exe" /nologo "/OUT:$OUT/bearssl.lib" @"$OUT/objs.rsp" > "$OUT/lib.log" 2>&1 || { cat "$OUT/lib.log"; exit 1; }
fi
echo "bearssl: $built compiled, $(ls "$OUT"/obj/*.obj | wc -l) in bearssl.lib"
