// Force-included (/FI) into the units listed in unit-flags.txt: names the game source uses from XDK 6130 that the
// installed XDK spells differently.
#ifndef X360_PRELUDE_H
#define X360_PRELUDE_H
#include <xtl.h>
// The game forward-declares `struct XVIDEO_MODE`; the XDK's is a typedef of _XVIDEO_MODE.
#define XVIDEO_MODE _XVIDEO_MODE
// XHashMemory* (SHA-1) were renamed ...SHA1Deprecated.
#pragma warning(disable : 4995 4996)
#define _XHASH_STATE _XHASH_STATE_SHA1
typedef XHASH_STATE_SHA1 XHASH_STATE;
#ifndef XHashMemoryBegin
#define XHashMemoryBegin XHashMemoryBeginSHA1Deprecated
#endif
#ifndef XHashMemoryUpdate
#define XHashMemoryUpdate XHashMemoryUpdateSHA1Deprecated
#endif
#ifndef XHashMemoryEnd
#define XHashMemoryEnd XHashMemoryEndSHA1Deprecated
#endif
#ifndef XN_CUSTOM_GAMEBANNERPRESSED
#define XN_CUSTOM_GAMEBANNERPRESSED XNID(0, _XNAREA_CUSTOM, 0x0002)
#endif
#endif
