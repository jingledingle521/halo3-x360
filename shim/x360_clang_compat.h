// Force-included into upstream port/ sources that the Xbox 360 build compiles as they are (upstream-sources.txt):
// the clang built-ins and newer language keywords they use, spelled for the XDK compiler. Those sources are compiled
// as C++ (/TP), also the .c ones, since this compiler's C is C89.
#ifndef X360_CLANG_COMPAT_H
#define X360_CLANG_COMPAT_H
#include <ppcintrinsics.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <float.h>

// ---- bit operations ----
// Count of leading zero bits; undefined for 0, as the clang built-in is.
#define __builtin_clz(x) ((int)_CountLeadingZeros((long)(x)))
// Count of trailing zero bits, from the lowest set bit (x & -x); undefined for 0.
#define __builtin_ctz(x) (31 - (int)_CountLeadingZeros((long)((unsigned long)(x) & (0UL - (unsigned long)(x)))))
// __builtin_bswap32 is deliberately not provided: upstream uses it to turn stream order into little-endian host
// order, which is wrong on this big-endian console. Each use gets an entry in unit-edits.json instead.
#define __builtin_memcpy memcpy
#define __builtin_memset memset
#define __builtin_memmove memmove
#define __builtin_memcmp memcmp
#define __builtin_strcmp strcmp
#define __builtin_offsetof(type, member) offsetof(type, member)
#define __builtin_fabs(x) fabs(x)
#define __builtin_isfinite(x) _finite(x)
#define __FLT_MAX__ FLT_MAX

// ---- compiler-provided type names ----
#define __SIZE_TYPE__ size_t
#define PORT_DATA_HAVE_STDINT 1
// The same types <stdint.h> uses here, so a header that repeats a typedef with these names agrees with it.
#define __INT8_TYPE__ signed char
#define __INT16_TYPE__ short
#define __INT32_TYPE__ int
#define __INT64_TYPE__ long long
#define __UINT8_TYPE__ unsigned char
#define __UINT16_TYPE__ unsigned short
#define __UINT32_TYPE__ unsigned int
#define __UINT64_TYPE__ unsigned long long
#define __INTPTR_TYPE__ int
#define __UINTPTR_TYPE__ unsigned int
#define __PTRDIFF_TYPE__ int

// ---- keywords ----
// `final` is also an ordinary member name in one source, so it is only removed where upstream-sources.txt asks.
#ifdef X360_KEYWORD_FINAL
#define final
#endif
#define constexpr const
// static_assert with or without a message (this compiler's own needs the message).
#define X360_PASTE2(a, b) a##b
#define X360_PASTE(a, b) X360_PASTE2(a, b)
#define static_assert(condition, ...) typedef char X360_PASTE(x360_static_assert_, __LINE__)[(condition) ? 1 : -1]
#define _Static_assert static_assert

// ---- brace-initialized temporaries (`type{a, b}`), rewritten to these calls by unit-edits.json ----
#ifdef __cplusplus
template <class T, class A, class B> inline T x360_make(A a, B b)
{
    T value = {a, b};
    return value;
}
template <class T, class A, class B, class C> inline T x360_make(A a, B b, C c)
{
    T value = {a, b, c};
    return value;
}
#endif

// ---- atomics (loads and stores up to 64 bits; exchanges and adds on 32-bit objects only) ----
#ifdef __cplusplus
extern "C" {
long __cdecl _InterlockedCompareExchange(long volatile *destination, long exchange, long comparand);
long __cdecl _InterlockedExchange(long volatile *destination, long value);
long __cdecl _InterlockedExchangeAdd(long volatile *destination, long value);
}
#pragma intrinsic(_InterlockedCompareExchange, _InterlockedExchange, _InterlockedExchangeAdd)

#define __ATOMIC_RELAXED 0
#define __ATOMIC_ACQUIRE 2
#define __ATOMIC_RELEASE 3
#define __ATOMIC_ACQ_REL 4
#define __ATOMIC_SEQ_CST 5

// A load or store of an aligned object no wider than a register is one instruction (the Xenon's registers are 64-bit:
// an aligned __int64 is one ld / std); the barriers give the ordering.
template <class T> inline T x360_atomic_load(const volatile T *p)
{
    typedef char at_most_eight_bytes[sizeof(T) <= 8 ? 1 : -1];
    T value = *p;
    __lwsync();
    return value;
}
template <class T, class V> inline void x360_atomic_store(volatile T *p, V value)
{
    typedef char at_most_eight_bytes[sizeof(T) <= 8 ? 1 : -1];
    __lwsync();
    *p = (T)value;
    __sync();
}
template <class T, class V> inline bool x360_atomic_compare_exchange(volatile T *p, T *expected, V desired)
{
    typedef char four_bytes[sizeof(T) == 4 ? 1 : -1];
    long old = _InterlockedCompareExchange((long volatile *)p, (long)(T)desired, (long)*expected);
    if (old == (long)*expected)
        return true;
    *expected = (T)old;
    return false;
}
template <class T, class V> inline T x360_atomic_fetch_add(volatile T *p, V value)
{
    typedef char four_bytes[sizeof(T) == 4 ? 1 : -1];
    return (T)_InterlockedExchangeAdd((long volatile *)p, (long)value);
}
template <class T, class V> inline T x360_atomic_exchange(volatile T *p, V value)
{
    typedef char four_bytes[sizeof(T) == 4 ? 1 : -1];
    return (T)_InterlockedExchange((long volatile *)p, (long)(T)value);
}
// A one-byte flag (atomic_flag): the exchange is done on the aligned word that holds it.
inline bool x360_atomic_test_and_set(volatile void *flag)
{
    uintptr_t address = (uintptr_t)flag;
    long volatile *word = (long volatile *)(address & ~(uintptr_t)3);
    long mask = 0xFFL << (8 * (3 - (int)(address & 3)));   // big-endian: byte 0 is the high byte
    for (;;) {
        long old = *word;
        if (old & mask)
            return true;
        if (_InterlockedCompareExchange(word, old | (0x01010101L & mask), old) == old)
            return false;
    }
}
inline void x360_atomic_clear(volatile void *flag)
{
    uintptr_t address = (uintptr_t)flag;
    long volatile *word = (long volatile *)(address & ~(uintptr_t)3);
    long mask = 0xFFL << (8 * (3 - (int)(address & 3)));
    for (;;) {
        long old = *word;
        if (_InterlockedCompareExchange(word, old & ~mask, old) == old)
            return;
    }
}
#define __atomic_load_n(p, order) x360_atomic_load(p)
#define __atomic_store_n(p, v, order) x360_atomic_store(p, v)
#define __atomic_compare_exchange_n(p, e, d, weak, s, f) x360_atomic_compare_exchange(p, e, d)
#define __atomic_fetch_add(p, v, order) x360_atomic_fetch_add(p, v)
#define __atomic_add_fetch(p, v, order) (x360_atomic_fetch_add(p, v) + (v))
#define __atomic_exchange_n(p, v, order) x360_atomic_exchange(p, v)
#define __atomic_thread_fence(order) __sync()   // a full barrier (PowerPC sync) for every memory order
// Upstream's port_cpu_lwsync / port_cpu_eieio use this on x86, where only the compiler can reorder. On the Xenon the
// hardware reorders too, so they get the real barrier.
#define __atomic_signal_fence(order) __sync()
#define __builtin_elementwise_sqrt(x) ((float)__fsqrts((double)(x)))   // the scalar float square root (fsqrts)
#define __atomic_test_and_set(p, order) x360_atomic_test_and_set(p)
#define __atomic_clear(p, order) x360_atomic_clear(p)
#define __builtin_ia32_pause() YieldProcessor()
#endif

// Used by the game units' portable branches (docs/PORTABLE.md), where the compat header is force-included too.
// A compiler barrier on x86; the PowerPC's lightweight sync orders the accesses as well.
// The compiler's own intrinsics, declared (the game's portable branches use them without including intrin.h).
#ifdef __cplusplus
extern "C" void _ReadWriteBarrier(void);
extern "C" void *_ReturnAddress(void);
#else
void _ReadWriteBarrier(void);
void *_ReturnAddress(void);
#endif
#pragma intrinsic(_ReturnAddress)
#pragma intrinsic(_ReadWriteBarrier)
#define __builtin_return_address(level) _ReturnAddress()
#define __builtin_trap() __debugbreak()
// Only the minidump writer asks for it (to record where the stack was); no frame pointer to give on this compiler.
#define __builtin_frame_address(level) ((void *)0)

// ---- 16-byte vector loads and stores ----
// The PC port's __lvx / __stvx (port/sdk/include/vectorintrinsics.h) copy 16 bytes from the address as given, and the
// portable branches are written and tested against that. The console's lvx / stvx ignore the low four address bits:
// on data that is not 16-byte aligned they read and write the 16 bytes around it, silently. The portable branches leave
// such data unaligned in places the retail link kept aligned (definitions without alignment, stack copies, the PC's own
// globals; tools/align_check.py lists the named ones): found when g_object_node_orientation_scratch, 8 bytes off, gave
// every object without animation a root node matrix of scale 0 (the main menu's sky culled, physics fed garbage).
// The unaligned forms are the same two instructions' result on aligned data and the PC's result on any data.
#include <vectorintrinsics.h>
static __forceinline __vector4 x360_vector_load16(const void *address)
{
    return __loadunalignedvector(address);
}
static __forceinline void x360_vector_store16(__vector4 value, void *address)
{
    __storeunalignedvector(value, address);
}
#define __lvx(base, offset) x360_vector_load16((const char *)(base) + (offset))
#define __stvx(value, base, offset) x360_vector_store16((value), (char *)(base) + (offset))
// The same trap from the compiler: an inlined memcpy into vector-typed storage (XMMATRIX, __vector4) is forwarded into
// the vector code that reads it, as lvx128 from the source with the destination's alignment assumed. The 2007 compiler
// retail was built with did not; the player view's projection matrices (offsets 0x104 and 0x668, not 16-byte aligned)
// were read 4 and 8 bytes off by c_screen_postprocess::postprocess_player_view (the motion blur's smear) and the
// lightmap shadow camera. A real call (the CRT's memcpy handles any alignment) keeps the copy a copy. Found with the
// patched Xenia's --log_misaligned_vmx and tools/misaligned_report.py (docs/DEBUG-LOOP.md).
#pragma function(memcpy)

#endif
