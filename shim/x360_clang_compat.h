// Force-included into upstream port/ sources that the Xbox 360 build compiles as they are: the few clang built-ins
// they use, spelled for the XDK compiler.
#ifndef X360_CLANG_COMPAT_H
#define X360_CLANG_COMPAT_H
#include <ppcintrinsics.h>
#include <string.h>
// Count of leading zero bits; undefined for 0, as the clang built-in is.
#define __builtin_clz(x) ((int)_CountLeadingZeros((long)(x)))
// Count of trailing zero bits, from the lowest set bit (x & -x); undefined for 0.
#define __builtin_ctz(x) (31 - (int)_CountLeadingZeros((long)((unsigned long)(x) & (0UL - (unsigned long)(x)))))
#define __builtin_memcpy memcpy
#define __builtin_memset memset
#endif
