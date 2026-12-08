// Xbox 360 host services for upstream's System Link transport (port/sdk/online: lan.c, xnet.c, winsock_offline.cpp).
//
// Those sources define the XNet and Winsock functions the game calls (XNetStartup, socket, sendto, ...) and carry the
// game's traffic over one plain UDP port, in the wire format the PC builds use. This file is what they ask of their
// host (lan_host.h), plus the few other host functions they reach.
//
// The console's own network functions cannot be called by their usual names here, because upstream's sources define
// those names for the game. They are reached as the XDK's wrappers reach them: the system's NetDll_* entry points,
// with the caller type first. That convention was read from the XDK's xnet.lib (each wrapper loads 1 into the first
// argument and shifts the rest; WSAGetLastError takes none).
//
// Plain UDP needs XNet started with security bypassed, which a retail-signed title cannot do: this runs on a
// development kit or an RGH/JTAG console. Nothing here has been run on hardware yet.
#include <xtl.h>
#include <winsockx.h>
#include <string.h>
#include <stdio.h>

#include "x360_config.h"

extern "C" {
#include "online/lan_host.h"

enum { k_caller_title = 1 };
int NetDll_XNetStartup(int caller, const XNetStartupParams *params);
int NetDll_WSAStartup(int caller, WORD version, WSADATA *data);
int NetDll_WSAGetLastError(void);
SOCKET NetDll_socket(int caller, int family, int type, int protocol);
int NetDll_closesocket(int caller, SOCKET s);
int NetDll_setsockopt(int caller, SOCKET s, int level, int name, const char *value, int length);
int NetDll_ioctlsocket(int caller, SOCKET s, long command, unsigned long *argument);
int NetDll_bind(int caller, SOCKET s, const struct sockaddr *name, int length);
int NetDll_sendto(int caller, SOCKET s, const char *data, int size, int flags, const struct sockaddr *to, int to_length);
int NetDll_recvfrom(int caller, SOCKET s, char *buffer, int size, int flags, struct sockaddr *from, int *from_length);
int NetDll_select(int caller, int count, fd_set *readable, fd_set *writable, fd_set *failed, const struct timeval *timeout);
DWORD NetDll_XNetGetTitleXnAddr(int caller, XNADDR *address);
void XeCryptRandom(BYTE *buffer, DWORD size);
void x360_live_autostart(void);
}

// ---- start-up -----------------------------------------------------------------------------------------------

extern "C" int lan_host_startup(void)
{
    XNetStartupParams params;
    memset(&params, 0, sizeof(params));
    params.cfgSizeOfStruct = sizeof(params);
    params.cfgFlags = XNET_STARTUP_BYPASS_SECURITY;
    // An XNet that is already started reports that; either way the stack is up afterwards.
    int xnet = NetDll_XNetStartup(k_caller_title, &params);
    WSADATA data;
    int wsa = NetDll_WSAStartup(k_caller_title, MAKEWORD(2, 2), &data);
    // docs/ONLINE.md step 0: on the BadUpdate console this start-up fails; say which call and with what.
    char text[160];
    sprintf_s(text, sizeof(text), "x360: network start-up: XNetStartup %d, WSAStartup %d, WSAGetLastError %d", xnet, wsa,
              wsa ? NetDll_WSAGetLastError() : 0);
    lan_host_log(text);
    // the online service, when halo3_x360.ini names one (x360_live_profile.cpp)
    if (wsa == 0)
        x360_live_autostart();
    return wsa == 0 ? 0 : -1;
}

// ---- the UDP socket -----------------------------------------------------------------------------------------
// Addresses and ports are host-order numbers in lan_host.h. The console is big-endian, so they are already in
// network order: no conversion.

static void socket_address(struct sockaddr_in *to, unsigned int address, unsigned short port)
{
    memset(to, 0, sizeof(*to));
    to->sin_family = AF_INET;
    to->sin_port = port;
    to->sin_addr.s_addr = address;
}

extern "C" int lan_host_open(unsigned short port, lan_host_socket *socket_out)
{
    *socket_out = LAN_HOST_NO_SOCKET;
    SOCKET s = NetDll_socket(k_caller_title, AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET)
        return LAN_HOST_FAILED;
    BOOL broadcast = TRUE;
    unsigned long non_blocking = 1;
    struct sockaddr_in local;
    socket_address(&local, INADDR_ANY, port);
    if (NetDll_setsockopt(k_caller_title, s, SOL_SOCKET, SO_BROADCAST, (const char *)&broadcast, sizeof(broadcast)) != 0 ||
        NetDll_ioctlsocket(k_caller_title, s, FIONBIO, &non_blocking) != 0) {
        NetDll_closesocket(k_caller_title, s);
        return LAN_HOST_FAILED;
    }
    // Plain UDP with a PC: the console's network stack delivers only XNet-secured traffic to a title's socket unless
    // the socket is marked insecure (option 0x5801, as console homebrew that talks to PCs sets it). Without it the
    // console sent its System Link broadcasts but heard nothing at all from the PC (2026-11-29).
    {
        BOOL insecure = TRUE;
        int marked = NetDll_setsockopt(k_caller_title, s, SOL_SOCKET, 0x5801, (const char *)&insecure, sizeof(insecure));
        char text[96];
        sprintf_s(text, sizeof(text), "x360: system link socket on port %u marked insecure: %s (%d)", (unsigned)port,
                  marked == 0 ? "ok" : "refused", marked == 0 ? 0 : NetDll_WSAGetLastError());
        lan_host_log(text);
    }
    if (NetDll_bind(k_caller_title, s, (const struct sockaddr *)&local, sizeof(local)) != 0) {
        int error = NetDll_WSAGetLastError();
        NetDll_closesocket(k_caller_title, s);
        return error == WSAEADDRINUSE ? LAN_HOST_IN_USE : LAN_HOST_FAILED;
    }
    *socket_out = (lan_host_socket)s;
    return LAN_HOST_OK;
}

extern "C" void lan_host_close(lan_host_socket socket)
{
    if (socket != LAN_HOST_NO_SOCKET)
        NetDll_closesocket(k_caller_title, (SOCKET)socket);
}

extern "C" int lan_host_send(lan_host_socket socket, const void *data, unsigned int size, unsigned int address,
    unsigned short port)
{
    struct sockaddr_in to;
    socket_address(&to, address, port);
    if (NetDll_sendto(k_caller_title, (SOCKET)socket, (const char *)data, (int)size, 0, (const struct sockaddr *)&to,
            sizeof(to)) != SOCKET_ERROR)
        return LAN_HOST_OK;
    switch (NetDll_WSAGetLastError()) {
    case WSAEWOULDBLOCK:
    case WSAENOBUFS:
        return LAN_HOST_WOULD_BLOCK;
    case WSAENETUNREACH:
    case WSAEHOSTUNREACH:
        return LAN_HOST_UNREACHABLE;
    default:
        return LAN_HOST_FAILED;
    }
}

extern "C" int lan_host_wait_readable(lan_host_socket socket, unsigned int timeout_ms)
{
    fd_set readable;
    FD_ZERO(&readable);
    FD_SET((SOCKET)socket, &readable);
    struct timeval timeout;
    timeout.tv_sec = (long)(timeout_ms / 1000);
    timeout.tv_usec = (long)(timeout_ms % 1000) * 1000;
    int ready = NetDll_select(k_caller_title, 0, &readable, 0, 0, &timeout);
    if (ready == SOCKET_ERROR)
        return LAN_HOST_FAILED;
    return ready > 0 ? 1 : 0;
}

extern "C" int lan_host_receive(lan_host_socket socket, void *buffer, unsigned int size, unsigned int *address,
    unsigned short *port)
{
    struct sockaddr_in from;
    int from_length = sizeof(from);
    memset(&from, 0, sizeof(from));
    int received = NetDll_recvfrom(k_caller_title, (SOCKET)socket, (char *)buffer, (int)size, 0,
        (struct sockaddr *)&from, &from_length);
    if (received == SOCKET_ERROR) {
        int error = NetDll_WSAGetLastError();
        if (error == WSAEWOULDBLOCK)
            return LAN_HOST_WOULD_BLOCK;
        if (error != WSAEMSGSIZE)   // a datagram longer than the buffer was truncated to it
            return LAN_HOST_FAILED;
        received = (int)size;
    }
    *address = from.sin_addr.s_addr;
    *port = from.sin_port;
    return received;
}

// The console reports its address but not its netmask. One interface is returned with a netmask of 0, which makes
// every peer count as directly reachable (all a console can do anyway), and the limited broadcast address.
extern "C" int lan_host_interfaces(lan_host_interface *interfaces, int capacity)
{
    if (capacity < 1)
        return 0;
    XNADDR title;
    memset(&title, 0, sizeof(title));
    DWORD state = NetDll_XNetGetTitleXnAddr(k_caller_title, &title);
    if (state == XNET_GET_XNADDR_PENDING || (state & XNET_GET_XNADDR_NONE) != 0 || title.ina.s_addr == 0)
        return 0;
    interfaces[0].address = title.ina.s_addr;
    interfaces[0].netmask = 0;
    interfaces[0].broadcast = 0xffffffffu;
    return 1;
}

// ---- clock, settings, log, memory ---------------------------------------------------------------------------

extern "C" unsigned long long lan_host_microseconds(void)
{
    LARGE_INTEGER count, frequency;
    QueryPerformanceCounter(&count);
    QueryPerformanceFrequency(&frequency);
    unsigned long long seconds = (unsigned long long)(count.QuadPart / frequency.QuadPart);
    unsigned long long rest = (unsigned long long)(count.QuadPart % frequency.QuadPart);
    return seconds * 1000000ull + rest * 1000000ull / (unsigned long long)frequency.QuadPart;
}

// The settings in halo3_x360.ini. HALO3_DATA, where live.c keeps the online account file (live_account.json), is the
// game's own folder unless the file names another.
extern "C" const char *lan_host_getenv(const char *name)
{
    const char *value = x360_config(name);
    if ((value == 0 || value[0] == 0) && strcmp(name, "HALO3_DATA") == 0)
        return "game:";   // live.c adds "/live_account.json"; x360_live_host.cpp turns '/' into '\'
    return value;
}

extern "C" void lan_host_log(const char *text)
{
    OutputDebugStringA(text);
    OutputDebugStringA("\n");
}

extern "C" void *lan_host_pages_alloc(unsigned int size)
{
    return VirtualAlloc(0, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);   // committed pages are zeroed
}

extern "C" void lan_host_pages_free(void *pages, unsigned int size)
{
    (void)size;
    if (pages != 0)
        VirtualFree(pages, 0, MEM_RELEASE);
}

// ---- the System Link lock, its condition and its thread ---------------------------------------------------------
// The condition is a semaphore and a count of waiters. A waiter that times out just as it is woken leaves one
// count behind, which the next waiter takes as a wake-up with nothing to do: lan.c rechecks what it waits for, as
// it must for the POSIX condition upstream uses on Linux.

static CRITICAL_SECTION g_lock;
static HANDLE g_condition;
static long g_waiters;
static LONG g_lock_state;   // 0: not made, 1: being made, 2: ready

static void lock_ready(void)
{
    if (g_lock_state == 2)
        return;
    if (InterlockedCompareExchange(&g_lock_state, 1, 0) == 0) {
        InitializeCriticalSection(&g_lock);
        g_condition = CreateSemaphoreA(0, 0, 0x7fffffff, 0);
        InterlockedExchange(&g_lock_state, 2);
    } else {
        while (g_lock_state != 2)
            Sleep(1);
    }
}

extern "C" void lan_host_lock(void)
{
    lock_ready();
    EnterCriticalSection(&g_lock);
}

extern "C" void lan_host_unlock(void) { LeaveCriticalSection(&g_lock); }

extern "C" void lan_host_wait(unsigned int timeout_ms)
{
    g_waiters++;
    LeaveCriticalSection(&g_lock);
    DWORD result = WaitForSingleObject(g_condition, timeout_ms == LAN_HOST_FOREVER ? INFINITE : timeout_ms);
    EnterCriticalSection(&g_lock);
    if (result != WAIT_OBJECT_0 && g_waiters > 0)
        g_waiters--;   // timed out before any wake counted this waiter
}

extern "C" void lan_host_wake_all(void)
{
    // called under the lock
    if (g_waiters > 0) {
        ReleaseSemaphore(g_condition, g_waiters, 0);
        g_waiters = 0;
    }
}

static HANDLE g_thread;
static void (*g_thread_entry)(void *);
static void *g_thread_argument;

static DWORD WINAPI thread_main(void *parameter)
{
    (void)parameter;
    XSetThreadProcessor(GetCurrentThread(), 4);   // a guess at a lightly used hardware thread: to confirm
    g_thread_entry(g_thread_argument);
    return 0;
}

extern "C" int lan_host_thread_start(void (*entry)(void *), void *argument)
{
    g_thread_entry = entry;
    g_thread_argument = argument;
    g_thread = CreateThread(0, 0x10000, thread_main, 0, 0, 0);
    return g_thread != 0 ? 0 : -1;
}

extern "C" void lan_host_thread_join(void)
{
    if (g_thread != 0) {
        WaitForSingleObject(g_thread, INFINITE);
        CloseHandle(g_thread);
        g_thread = 0;
    }
}

// ---- other host functions the transport reaches -----------------------------------------------------------------

// Random bytes for key material, session ids and the console's identity, from the system's generator. Xenia's
// XeCryptRandom fills the buffer with 0xFD (seen 2026-12-07: session id 8dfdfdfdfdfdfdfd), so every emulated console
// would make the same ids and keys; the bytes are also mixed with the clock and a counter through a 64-bit mixer
// (splitmix64). On a console the system's bytes are random already and the mixing changes nothing that matters.
extern "C" int port_host_random(void *buffer, unsigned long size)
{
    XeCryptRandom((BYTE *)buffer, size);
    static LONG s_calls;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    unsigned long long state = (unsigned long long)now.QuadPart ^ ((unsigned long long)GetTickCount() << 32) ^
        ((unsigned long long)(unsigned long)InterlockedIncrement(&s_calls) * 0x9e3779b97f4a7c15ull);
    BYTE *bytes = (BYTE *)buffer;
    for (unsigned long i = 0; i < size; i += 8) {
        state += 0x9e3779b97f4a7c15ull;
        unsigned long long z = state;
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        z ^= z >> 31;
        for (unsigned long j = 0; j < 8 && i + j < size; j++)
            bytes[i + j] ^= (BYTE)(z >> (8 * j));
    }
    return 1;
}

// The console's identity file (lan.c keeps a MAC-like identifier across runs) lives next to the game. Each returns 0
// (ERROR_SUCCESS) or a Win32 error, as upstream's storage.h says. The write is not atomic here.
static int data_path(const char *name, char path[160])
{
    static const char prefix[] = "game:\\halo3_x360_";
    unsigned length = (unsigned)strlen(name);
    if (sizeof(prefix) + length > 160)
        return 0;
    memcpy(path, prefix, sizeof(prefix) - 1);
    for (unsigned i = 0; i <= length; i++)
        path[sizeof(prefix) - 1 + i] = (name[i] == '/' || name[i] == '\\') ? '_' : name[i];
    return 1;
}

extern "C" unsigned int port_storage_data_read(const char *name, void *buffer, unsigned int capacity, unsigned int *size)
{
    char path[160];
    *size = 0;
    if (!data_path(name, path))
        return ERROR_FILENAME_EXCED_RANGE;
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
    if (file == INVALID_HANDLE_VALUE)
        return ERROR_FILE_NOT_FOUND;
    DWORD length = GetFileSize(file, 0);
    unsigned int result = ERROR_SUCCESS;
    *size = length;
    if (length > capacity) {
        result = ERROR_INSUFFICIENT_BUFFER;
    } else {
        DWORD read = 0;
        if (!ReadFile(file, buffer, length, &read, 0) || read != length)
            result = ERROR_READ_FAULT;
    }
    CloseHandle(file);
    return result;
}

extern "C" unsigned int port_storage_data_write(const char *name, const void *data, unsigned int size)
{
    char path[160];
    if (!data_path(name, path))
        return ERROR_FILENAME_EXCED_RANGE;
    HANDLE file = CreateFileA(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    if (file == INVALID_HANDLE_VALUE)
        return GetLastError();
    DWORD written = 0;
    unsigned int result = WriteFile(file, data, size, &written, 0) && written == size ? ERROR_SUCCESS : ERROR_WRITE_FAULT;
    CloseHandle(file);
    return result;
}

// A file the transport could not read is left where it is; the next write replaces it.
extern "C" unsigned int port_storage_data_set_aside(const char *name) { (void)name; return ERROR_SUCCESS; }
// One process runs on a console: nothing to lock against.
extern "C" unsigned int port_storage_data_lock(const char *name) { (void)name; return ERROR_SUCCESS; }

// ---- upstream's online service ------------------------------------------------------------------------------
// live.c is compiled (its host: x360_live_host.cpp). The QoS service release lives in the PC's xlive_offline.cpp,
// which is not: no QoS listens are handed to it here.

extern "C" int port_live_qos_service_release(void *qos) { (void)qos; return 0; }
