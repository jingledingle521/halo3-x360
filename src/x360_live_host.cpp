// Xbox 360 host services for upstream's Live client (port/sdk/online/live.c, live_host.h): TCP, DNS, a lock with a
// wait, threads and the account file, for signing in to the PC port's online service (docs/ONLINE.md, step 1).
//
// The sockets are the console's, reached by the system's NetDll_* entry points as x360_lan.cpp reaches them (upstream's
// winsock_offline.cpp defines the plain Winsock names for the game). Addresses and ports are host-order numbers in
// live_host.h; the console is big-endian, so they are already in network order.
//
// TLS (an https:// HALO3_LIVE_SERVER, which the service needs for its account calls) is src/x360_tls.cpp, with BearSSL.
#include <xtl.h>
#include <winsockx.h>
#include <string.h>
#include <stdio.h>

extern "C" {
#include "online/live_host.h"

enum { k_caller_title = 1 };
const char *lan_host_getenv(const char *name);
int NetDll_WSAGetLastError(void);
SOCKET NetDll_socket(int caller, int family, int type, int protocol);
int NetDll_closesocket(int caller, SOCKET s);
int NetDll_shutdown(int caller, SOCKET s, int how);
int NetDll_setsockopt(int caller, SOCKET s, int level, int name, const char *value, int length);
int NetDll_getsockopt(int caller, SOCKET s, int level, int name, char *value, int *length);
int NetDll_ioctlsocket(int caller, SOCKET s, long command, unsigned long *argument);
int NetDll_connect(int caller, SOCKET s, const struct sockaddr *name, int length);
int NetDll_send(int caller, SOCKET s, const char *data, int size, int flags);
int NetDll_recv(int caller, SOCKET s, char *buffer, int size, int flags);
int NetDll_select(int caller, int count, fd_set *readable, fd_set *writable, fd_set *failed, const struct timeval *timeout);
int NetDll_XNetDnsLookup(int caller, const char *host, WSAEVENT event, XNDNS **result);
int NetDll_XNetDnsRelease(int caller, XNDNS *result);
int lan_host_startup(void);   // x360_lan.cpp: XNet and Winsock started (security bypassed)
void lan_host_log(const char *text);
}

// ---- start-up and DNS ---------------------------------------------------------------------------------------

extern "C" int live_host_startup(void)
{
    static int s_started = 0;
    if (!s_started)
        s_started = lan_host_startup() == 0 ? 1 : 0;
    return s_started ? 0 : -1;
}

// A dotted address ("132.145.211.66"), in this console's (network) order: 1, or 0 when `host` is not one.
static int dotted_address(const char *host, unsigned int *ipv4_out)
{
    unsigned int parts[4], count = 0, value = 0;
    const char *p = host;
    int digits = 0;
    for (;; p++) {
        if (*p >= '0' && *p <= '9' && value <= 255) {
            value = value * 10 + (unsigned)(*p - '0');
            digits++;
        } else if ((*p == '.' || *p == 0) && digits && value <= 255 && count < 4) {
            parts[count++] = value;
            value = 0;
            digits = 0;
            if (*p == 0)
                break;
        } else {
            count = 0;
            break;
        }
    }
    if (count != 4)
        return 0;
    *ipv4_out = (parts[0] << 24) | (parts[1] << 16) | (parts[2] << 8) | parts[3];
    return 1;
}

extern "C" int live_host_resolve(const char *host, unsigned int *ipv4_out)
{
    if (live_host_startup() != 0)
        return -1;
    if (dotted_address(host, ipv4_out))
        return 0;   // a dotted address needs no lookup
    // Never Microsoft's Xbox Live (x360_live_identity.cpp): its names are not looked up.
    static const char *const k_refused[] = { "xboxlive.com", "xbox.com", "live.com", "live.net", "microsoft.com" };
    const size_t host_length = strlen(host);
    for (int i = 0; i < (int)(sizeof(k_refused) / sizeof(k_refused[0])); i++) {
        const size_t length = strlen(k_refused[i]);
        if (host_length >= length && _stricmp(host + host_length - length, k_refused[i]) == 0 &&
            (host_length == length || host[host_length - length - 1] == '.')) {
            lan_host_log("x360: live: a Microsoft Xbox Live name was not looked up");
            return -1;
        }
    }
    // HALO3_LIVE_ADDRESS: the Live server's address, for a network whose DNS answers wrongly for its name. The server
    // is still asked for by name (HALO3_LIVE_SERVER: the HTTP Host header live.c sends), only the lookup is skipped.
    const char *server = lan_host_getenv("HALO3_LIVE_SERVER");
    const char *address = lan_host_getenv("HALO3_LIVE_ADDRESS");
    if (address && address[0] && server && host[0] && strstr(server, host)) {
        if (!dotted_address(address, ipv4_out)) {
            lan_host_log("x360: live: HALO3_LIVE_ADDRESS is not an address like 132.145.211.66; looking the name up");
        } else {
            static LONG s_logged;
            if (InterlockedExchange(&s_logged, 1) == 0) {
                char text[160];
                sprintf_s(text, sizeof(text), "x360: live: %s is %s (HALO3_LIVE_ADDRESS, no lookup)", host, address);
                lan_host_log(text);
            }
            return 0;
        }
    }
    HANDLE event = CreateEvent(0, TRUE, FALSE, 0);
    if (!event)
        return -1;
    XNDNS *dns = 0;
    int result = -1;
    if (NetDll_XNetDnsLookup(k_caller_title, host, event, &dns) == 0 && dns) {
        WaitForSingleObject(event, 15000);
        if (dns->iStatus == 0 && dns->cina > 0) {
            *ipv4_out = (unsigned int)dns->aina[0].s_addr;   // network order is this console's order
            result = 0;
        }
        char text[160];
        sprintf_s(text, sizeof(text), "x360: live: %s resolves to %u.%u.%u.%u (status %d)", host,
            result == 0 ? (*ipv4_out >> 24) : 0, result == 0 ? (*ipv4_out >> 16) & 255 : 0,
            result == 0 ? (*ipv4_out >> 8) & 255 : 0, result == 0 ? *ipv4_out & 255 : 0, dns->iStatus);
        lan_host_log(text);
        NetDll_XNetDnsRelease(k_caller_title, dns);
    }
    CloseHandle(event);
    return result;
}

// ---- TCP ----------------------------------------------------------------------------------------------------

static int would_block(int error) { return error == WSAEWOULDBLOCK || error == WSAEINPROGRESS || error == WSAEALREADY; }

extern "C" int live_host_tcp_open(int nonblocking, live_host_socket *sock_out)
{
    *sock_out = LIVE_HOST_NO_SOCKET;
    if (live_host_startup() != 0)
        return LIVE_HOST_FAILED;
    SOCKET s = NetDll_socket(k_caller_title, AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET)
        return LIVE_HOST_FAILED;
    // as the System Link socket: plain (not XNet-secured) traffic with a server on the internet
    BOOL insecure = TRUE;
    NetDll_setsockopt(k_caller_title, s, SOL_SOCKET, 0x5801, (const char *)&insecure, sizeof(insecure));
    BOOL no_delay = TRUE;
    NetDll_setsockopt(k_caller_title, s, IPPROTO_TCP, TCP_NODELAY, (const char *)&no_delay, sizeof(no_delay));
    if (nonblocking) {
        unsigned long on = 1;
        if (NetDll_ioctlsocket(k_caller_title, s, FIONBIO, &on) != 0) {
            NetDll_closesocket(k_caller_title, s);
            return LIVE_HOST_FAILED;
        }
    }
    *sock_out = (live_host_socket)s;
    return LIVE_HOST_OK;
}

extern "C" int live_host_tcp_set_nonblocking(live_host_socket sock, int nonblocking)
{
    unsigned long on = nonblocking ? 1ul : 0ul;
    return NetDll_ioctlsocket(k_caller_title, (SOCKET)sock, FIONBIO, &on) == 0 ? LIVE_HOST_OK : LIVE_HOST_FAILED;
}

extern "C" int live_host_tcp_connect(live_host_socket sock, unsigned int ipv4, unsigned short port)
{
    struct sockaddr_in to;
    memset(&to, 0, sizeof(to));
    to.sin_family = AF_INET;
    to.sin_port = port;
    to.sin_addr.s_addr = ipv4;
    if (NetDll_connect(k_caller_title, (SOCKET)sock, (const struct sockaddr *)&to, sizeof(to)) == 0)
        return LIVE_HOST_OK;
    return would_block(NetDll_WSAGetLastError()) ? LIVE_HOST_IN_PROGRESS : LIVE_HOST_FAILED;
}

// HALO3_LIVE_LOG: a plain HTTP exchange on these connections (the game's own, to the title servers; live.c's are TLS
// and never start with a request line) is followed in the log: its request and status lines, then every send and
// receive on that socket with its size, the end of the response and any error.
static int select_one(live_host_socket sock, int *readable, int *writable, int *error, unsigned int timeout_ms);

namespace {
int g_trace_enabled = -1;
SOCKET g_traced[16];

bool trace_enabled()
{
    if (g_trace_enabled < 0) {
        const char *log = lan_host_getenv("HALO3_LIVE_LOG");
        g_trace_enabled = log && log[0] && log[0] != '0' ? 1 : 0;
    }
    return g_trace_enabled != 0;
}

bool traced(SOCKET s)
{
    for (int i = 0; i < 16; i++)
        if (g_traced[i] == s)
            return true;
    return false;
}

void trace_socket(SOCKET s, bool on)
{
    for (int i = 0; i < 16; i++) {
        if (on ? g_traced[i] == 0 : g_traced[i] == s) {
            g_traced[i] = on ? s : 0;
            return;
        }
    }
}

void trace_line(SOCKET s, const char *what, const char *data, int size)
{
    int length = 0;
    while (length < size && length < 200 && data[length] != '\r' && data[length] != '\n')
        length++;
    char text[256];
    sprintf_s(text, sizeof(text), "x360: live: title server %u %s: %.*s", (unsigned)s, what, length, data);
    lan_host_log(text);
}

void trace_event(SOCKET s, const char *what, int value)
{
    char text[96];
    sprintf_s(text, sizeof(text), "x360: live: title server %u %s %d", (unsigned)s, what, value);
    lan_host_log(text);
}
}

extern "C" int live_host_tcp_send(live_host_socket sock, const void *data, int size)
{
    const SOCKET s = (SOCKET)sock;
    const char *bytes = (const char *)data;
    if (trace_enabled() && size >= 5 &&
        (strncmp(bytes, "GET ", 4) == 0 || strncmp(bytes, "POST ", 5) == 0 || strncmp(bytes, "PUT ", 4) == 0)) {
        if (!traced(s))
            trace_socket(s, true);
        trace_line(s, "request", bytes, size);
    }
    int sent = NetDll_send(k_caller_title, s, bytes, size, 0);
    const int error = sent >= 0 ? 0 : NetDll_WSAGetLastError();
    if (g_trace_enabled > 0 && traced(s))
        trace_event(s, sent >= 0 ? "sent" : "send error", sent >= 0 ? sent : error);
    if (sent >= 0)
        return sent;
    return error == WSAEWOULDBLOCK ? LIVE_HOST_WOULD_BLOCK : LIVE_HOST_FAILED;
}

extern "C" int live_host_tcp_recv(live_host_socket sock, void *buffer, int size)
{
    const SOCKET s = (SOCKET)sock;
    int received = NetDll_recv(k_caller_title, s, (char *)buffer, size, 0);
    int error = received >= 0 ? 0 : NetDll_WSAGetLastError();
    if (received < 0 && (error == 0 || error == ERROR_IO_PENDING)) {
        // A failure with no reason given, or "pending": Xenia answers a non-blocking receive with nothing yet those
        // ways (seen 2026-12-07 on the title server's first reply). Nothing waiting is "would block"; data waiting is
        // read again.
        int readable = 0;
        if (select_one(sock, &readable, 0, 0, 0) >= 0 && !readable) {
            error = WSAEWOULDBLOCK;
        } else {
            received = NetDll_recv(k_caller_title, s, (char *)buffer, size, 0);
            error = received >= 0 ? 0 : NetDll_WSAGetLastError();
        }
    }
    if (g_trace_enabled > 0 && traced(s)) {
        if (received >= 5 && strncmp((const char *)buffer, "HTTP/", 5) == 0)
            trace_line(s, "response", (const char *)buffer, received);
        if (received > 0)
            trace_event(s, "received", received);
        else if (received == 0)
            trace_event(s, "closed by the server after asking for", size);
        else if (error != WSAEWOULDBLOCK)
            trace_event(s, "receive error", error);
    }
    if (received >= 0)
        return received;
    return error == WSAEWOULDBLOCK ? LIVE_HOST_WOULD_BLOCK : LIVE_HOST_FAILED;
}

static int select_one(live_host_socket sock, int *readable, int *writable, int *error, unsigned int timeout_ms)
{
    fd_set r, w, e;
    FD_ZERO(&r);
    FD_ZERO(&w);
    FD_ZERO(&e);
    FD_SET((SOCKET)sock, &r);
    FD_SET((SOCKET)sock, &w);
    FD_SET((SOCKET)sock, &e);
    struct timeval tv;
    tv.tv_sec = (long)(timeout_ms / 1000u);
    tv.tv_usec = (long)((timeout_ms % 1000u) * 1000u);
    int rc = NetDll_select(k_caller_title, 0, readable ? &r : 0, writable ? &w : 0, error ? &e : 0, &tv);
    if (rc < 0)
        return -1;
    if (readable)
        *readable = FD_ISSET((SOCKET)sock, &r) ? 1 : 0;
    if (writable)
        *writable = FD_ISSET((SOCKET)sock, &w) ? 1 : 0;
    if (error)
        *error = FD_ISSET((SOCKET)sock, &e) ? 1 : 0;
    return rc;
}

extern "C" int live_host_tcp_poll(live_host_socket sock, int *readable, int *writable, int *error)
{
    int r = 0, w = 0, e = 0;
    if (select_one(sock, &r, &w, &e, 0) < 0)
        return LIVE_HOST_FAILED;
    if (readable)
        *readable = r;
    if (writable)
        *writable = w;
    if (error)
        *error = e;
    return LIVE_HOST_OK;
}

extern "C" int live_host_tcp_wait_connect(live_host_socket sock, unsigned int timeout_ms)
{
    int w = 0, e = 0;
    if (select_one(sock, 0, &w, &e, timeout_ms) <= 0 || e || !w)
        return LIVE_HOST_FAILED;
    int so_error = 0, length = sizeof(so_error);
    if (NetDll_getsockopt(k_caller_title, (SOCKET)sock, SOL_SOCKET, 0x1007 /* SO_ERROR: not in the XDK's headers */, (char *)&so_error, &length) == 0 && so_error)
        return LIVE_HOST_FAILED;
    return LIVE_HOST_OK;
}

extern "C" int live_host_tcp_wait_readable(live_host_socket sock, unsigned int timeout_ms)
{
    int r = 0;
    int rc = select_one(sock, &r, 0, 0, timeout_ms);
    if (rc < 0)
        return LIVE_HOST_FAILED;
    return r ? 1 : 0;
}

extern "C" int live_host_tcp_pending(live_host_socket sock, unsigned int *bytes_out)
{
    unsigned long available = 0;
    if (NetDll_ioctlsocket(k_caller_title, (SOCKET)sock, FIONREAD, &available) != 0)
        return LIVE_HOST_FAILED;
    *bytes_out = (unsigned int)available;
    return LIVE_HOST_OK;
}

extern "C" int live_host_tcp_shutdown(live_host_socket sock, int how)
{
    return NetDll_shutdown(k_caller_title, (SOCKET)sock, how) == 0 ? LIVE_HOST_OK : LIVE_HOST_FAILED;
}

extern "C" void live_host_tcp_close(live_host_socket sock)
{
    if (sock == LIVE_HOST_NO_SOCKET)
        return;
    if (g_trace_enabled > 0 && traced((SOCKET)sock)) {
        trace_event((SOCKET)sock, "closed by the game", 0);
        trace_socket((SOCKET)sock, false);
    }
    NetDll_closesocket(k_caller_title, (SOCKET)sock);
}

// ---- TLS: src/x360_tls.cpp (BearSSL) -------------------------------------------------------------------------

// ---- the lock and its wait ----------------------------------------------------------------------------------
// A critical section and a semaphore: live_host_wait counts itself a waiter and sleeps on the semaphore; wake_all
// releases one count per waiter. A wait that times out as a wake arrives leaves a count behind, which only makes a
// later wait return early: live.c re-checks its condition after every wait.

namespace {
CRITICAL_SECTION g_lock;
HANDLE g_wake;
LONG g_waiters;
volatile LONG g_ready;

void lock_ready()
{
    if (g_ready == 2)
        return;
    if (InterlockedCompareExchange(&g_ready, 1, 0) == 0) {
        InitializeCriticalSection(&g_lock);
        g_wake = CreateSemaphore(0, 0, 0x7fffffff, 0);
        InterlockedExchange(&g_ready, 2);
    }
    while (g_ready != 2)
        Sleep(0);
}
}

extern "C" void live_host_lock(void)
{
    lock_ready();
    EnterCriticalSection(&g_lock);
}

extern "C" void live_host_unlock(void) { LeaveCriticalSection(&g_lock); }

extern "C" void live_host_wait(unsigned int timeout_ms)
{
    g_waiters++;
    LeaveCriticalSection(&g_lock);
    DWORD result = WaitForSingleObject(g_wake, timeout_ms == LIVE_HOST_FOREVER ? INFINITE : timeout_ms);
    EnterCriticalSection(&g_lock);
    if (result != WAIT_OBJECT_0 && g_waiters > 0)
        g_waiters--;
}

extern "C" void live_host_wake_all(void)
{
    if (g_waiters > 0) {
        ReleaseSemaphore(g_wake, g_waiters, 0);
        g_waiters = 0;
    }
}

// ---- threads ------------------------------------------------------------------------------------------------

namespace {
struct thread_start {
    void (*entry)(void *);
    void *arg;
};

DWORD WINAPI thread_trampoline(void *p)
{
    thread_start start = *(thread_start *)p;
    HeapFree(GetProcessHeap(), 0, p);
    start.entry(start.arg);
    return 0;
}
}

extern "C" int live_host_thread_start(void (*entry)(void *), void *arg)
{
    thread_start *start = (thread_start *)HeapAlloc(GetProcessHeap(), 0, sizeof(thread_start));
    if (!start)
        return -1;
    start->entry = entry;
    start->arg = arg;
    // 64 KB: live.c's worker builds HTTP requests and JSON in stack buffers of a few KB
    HANDLE thread = CreateThread(0, 128 * 1024, thread_trampoline, start, 0, 0);   // room for TLS (x360_tls.cpp)
    if (!thread) {
        HeapFree(GetProcessHeap(), 0, start);
        return -1;
    }
    CloseHandle(thread);
    return 0;
}

extern "C" unsigned long live_host_thread_id(void) { return GetCurrentThreadId(); }

extern "C" void live_host_sleep_ms(unsigned int ms) { Sleep(ms); }

// ---- the account file ---------------------------------------------------------------------------------------
// live.c joins its data folder (HALO3_DATA, default game:\) and the file name with '/'; the console's paths use '\'.
//
// The console's disk (FATX) takes file names of at most 42 characters, and live.c's per-profile account file is
// live_account.<profile>.<16 hex digits>.json: 47 characters for "jingledingle", up to 50. A longer name failed to
// save or load on hardware (Xenia keeps files on the PC's disk and never showed it; seen 2026-12-07). Such a name has
// its "live_account." prefix shortened to "la.": la.jingledingle.82E6B041B1844719.json, at most 40 characters. A PC's
// account file copied to the console goes under that name.

static const unsigned int k_fatx_name_max = 42;

static void console_path(const char *path, char *out, unsigned int capacity)
{
    unsigned int i = 0;
    for (; path[i] && i + 1 < capacity; i++)
        out[i] = path[i] == '/' ? '\\' : path[i];
    out[i] = 0;
    char *name = strrchr(out, '\\');
    name = name ? name + 1 : (strchr(out, ':') ? strchr(out, ':') + 1 : out);
    static const char k_long[] = "live_account.";
    static const char k_short[] = "la.";
    if (strlen(name) > k_fatx_name_max && strncmp(name, k_long, sizeof(k_long) - 1) == 0) {
        const char *rest = name + sizeof(k_long) - 1;
        memmove(name + sizeof(k_short) - 1, rest, strlen(rest) + 1);
        memcpy(name, k_short, sizeof(k_short) - 1);
    }
}

extern "C" int live_host_read_file(const char *path, char *buffer, unsigned int capacity)
{
    char name[MAX_PATH];
    console_path(path, name, sizeof(name));
    HANDLE file = CreateFileA(name, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (file == INVALID_HANDLE_VALUE)
        return -1;
    DWORD read = 0;
    BOOL ok = ReadFile(file, buffer, capacity ? capacity - 1 : 0, &read, 0);
    CloseHandle(file);
    if (!ok)
        return -1;
    if (capacity)
        buffer[read] = 0;
    return (int)read;
}

extern "C" int live_host_write_file(const char *path, const char *data, unsigned int size)
{
    char name[MAX_PATH];
    console_path(path, name, sizeof(name));
    HANDLE file = CreateFileA(name, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (file == INVALID_HANDLE_VALUE)
        return -1;
    DWORD written = 0;
    BOOL ok = WriteFile(file, data, size, &written, 0) && written == size;
    CloseHandle(file);
    return ok ? (int)written : -1;
}
