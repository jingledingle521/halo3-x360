// The game's view of Live: a console profile signed in to SlopBox Live (port/sdk/online/live.c, from the port menu or
// at start-up) counts as signed in to Live, with the online privileges, so Halo 3's online menus open for it.
//
// XUserGetSigninState and XUserCheckPrivilege are xapilib members, not imports (docs/ONLINE.md): these definitions
// take their place at link time. Everything else comes from the console's own XAM (XamUserGetSigninState,
// XamUserCheckPrivilege): a profile that is not on SlopBox Live reads exactly as the system says. The profile itself
// is not changed; this is only what the game is told while it runs.
//
// Still to come (docs/ONLINE.md, step 3): the online XUID and the sessions (XSession*), so a game started from those
// menus still goes through the console's own Live library, which has no service behind it.
#include <xtl.h>
#include <winsockx.h>
#include <stdio.h>
#include <string.h>

extern "C" {
int port_live_user_signed_in(unsigned int user_index);
void lan_host_log(const char *text);
DWORD WINAPI XamUserCheckPrivilege(DWORD user_index, DWORD privilege, PBOOL result);
}

namespace {
bool on_slopbox_live(DWORD user_index, XUSER_SIGNIN_STATE system_state)
{
    return user_index < 4 && system_state == eXUserSigninState_SignedInLocally &&
           port_live_user_signed_in((unsigned int)user_index) != 0;
}
}

extern "C" XUSER_SIGNIN_STATE WINAPI XUserGetSigninState(DWORD user_index)
{
    const XUSER_SIGNIN_STATE state = (XUSER_SIGNIN_STATE)XamUserGetSigninState(user_index);
    return on_slopbox_live(user_index, state) ? eXUserSigninState_SignedInToLive : state;
}

extern "C" DWORD WINAPI XUserCheckPrivilege(DWORD user_index, XPRIVILEGE_TYPE privilege, PBOOL result)
{
    if (result && on_slopbox_live(user_index, (XUSER_SIGNIN_STATE)XamUserGetSigninState(user_index))) {
        *result = TRUE;   // multiplayer, communications, profile viewing, user content: all allowed on SlopBox Live
        return ERROR_SUCCESS;
    }
    return XamUserCheckPrivilege(user_index, (DWORD)privilege, result);
}

// The game's per-user cache (network_globals.cpp) reads Live membership from XUserGetSigninInfo, not from the two above:
// the LIVE_ENABLED flag (silver or gold), the signed-in-to-Live state, and the online XUID. Another xapilib member
// (xusergetsignininfo.obj). On SlopBox Live: the account's XUID as the online one, and its gamertag.
extern "C" {
unsigned long long port_live_user_xuid(unsigned int user_index);
const char *port_live_user_gamertag(unsigned int user_index);
DWORD WINAPI XamUserGetSigninInfo(DWORD user_index, DWORD flags, PXUSER_SIGNIN_INFO info);   // xam.xex, not in xam.h
}

extern "C" DWORD WINAPI XUserGetSigninInfo(DWORD user_index, DWORD flags, PXUSER_SIGNIN_INFO info)
{
    const DWORD status = XamUserGetSigninInfo(user_index, flags, info);
    if (status != ERROR_SUCCESS || !info || (info->dwInfoFlags & XUSER_INFO_FLAG_GUEST) ||
        !on_slopbox_live(user_index, info->UserSigninState))
        return status;
    info->dwInfoFlags |= XUSER_INFO_FLAG_LIVE_ENABLED;
    info->UserSigninState = eXUserSigninState_SignedInToLive;
    if (flags & XUSER_GET_SIGNIN_INFO_ONLINE_XUID_ONLY) {
        const unsigned long long xuid = port_live_user_xuid((unsigned int)user_index);
        if (xuid)
            info->xuid = xuid;
    }
    const char *gamertag = port_live_user_gamertag((unsigned int)user_index);
    if (gamertag && gamertag[0])
        strncpy_s(info->szUserName, sizeof(info->szUserName), gamertag, _TRUNCATE);
    return status;
}

// The game counts itself connected to Live only after the system reports it (XN_LIVE_CONNECTIONCHANGED with
// XONLINE_S_LOGON_CONNECTION_ESTABLISHED), which an offline profile never gets. user_interface_messages.cpp (unit-edits)
// asks this on every pass over its notifications: 1 while SlopBox Live has a signed-in user, 2 once it has none again.
// "Connected" is said again every 64 passes: the game clears its flag on a transport restart and waits for the system
// to say it again, and setting it twice does nothing.
extern "C" long x360_live_connection_event(void)
{
    static long s_reported;   // 0: nothing said yet, 1: connected, 2: disconnected
    static unsigned long s_pass;
    bool any = false;
    for (DWORD u = 0; u < 4 && !any; u++)
        any = on_slopbox_live(u, (XUSER_SIGNIN_STATE)XamUserGetSigninState(u));
    if (any && s_reported != 1) {
        s_reported = 1;
        lan_host_log("x360: live: SlopBox Live connected (the game's Live connection notice)");
        return 1;
    }
    if (any && (++s_pass & 63) == 0)
        return 1;
    if (!any && s_reported == 1) {
        s_reported = 2;
        lan_host_log("x360: live: SlopBox Live disconnected");
        return 2;
    }
    return 0;
}

// ---- never Microsoft's Xbox Live -------------------------------------------------------------------------------
// The game's own Live services reach Microsoft's servers through these (XSession's and the stats' service addresses,
// the title servers, the datacenter QoS probe). Halo 3 here plays on SlopBox Live only, so the game never opens a
// connection to Xbox Live even on a console with no Live blocker. The title servers (LSPs: playlists, title files,
// stats uploads) are SlopBox Live's: the list its server gives, at the secure addresses live.c hands out, which
// upstream's Winsock (winsock_offline.cpp) carries over a plain TCP connection, as on the PC.
extern "C" {
typedef struct x360_live_title_server {   // live.h's port_live_title_server
    unsigned int address;   // host order (the console's network order)
    unsigned short port;
    unsigned int flags;
    char description[200];
} x360_live_title_server;
int port_live_signed_in(void);
int port_live_server_to_inaddr(unsigned int server_ip, unsigned int service_id, unsigned int *secure_out);
int port_live_fetch_title_servers(unsigned int title_id, x360_live_title_server *out, int capacity, int *count_out);
}

namespace {
void note_refused(LONG *logged, const char *what)
{
    if (InterlockedExchange(logged, 1) == 0) {
        char text[160];
        sprintf_s(text, sizeof(text), "x360: live: %s refused (the game never contacts Xbox Live)", what);
        lan_host_log(text);
    }
}

const DWORD k_title_server_limit = 16;
XTITLE_SERVER_INFO g_title_servers[k_title_server_limit];
DWORD g_title_server_count;
DWORD g_title_server_position;
DWORD g_title_server_items_per_call;
HANDLE g_title_server_handle;   // the one SlopBox Live enumeration open (the game keeps at most one)
}

extern "C" INT WSAAPI XNetServerToInAddr(const IN_ADDR ina, DWORD service_id, IN_ADDR *pina)
{
    static LONG s_logged;
    if (pina == 0)
        return WSAEINVAL;
    pina->s_addr = 0;
    unsigned int secure = 0;
    if (port_live_signed_in() && port_live_server_to_inaddr(ina.s_addr, service_id, &secure) == 0) {
        pina->s_addr = secure;
        return 0;
    }
    note_refused(&s_logged, "XNetServerToInAddr");
    return WSAEACCES;
}

// online_lsp_xenon.cpp's search for the title servers calls these two in place of XTitleServerCreateEnumerator and
// XEnumerate (unit-edits.json). On SlopBox Live the list is the one live.c fetched at sign-in; otherwise, and for any
// other enumeration, the system's own calls answer.
extern "C" DWORD x360_title_server_create_enumerator(LPCSTR server_info, DWORD items, PDWORD buffer_size, PHANDLE handle)
{
    if (!port_live_signed_in())
        return XTitleServerCreateEnumerator(server_info, items, buffer_size, handle);
    if (handle == 0 || items == 0)
        return ERROR_INVALID_PARAMETER;
    x360_live_title_server fetched[k_title_server_limit];
    int fetched_count = 0;
    if (port_live_fetch_title_servers(0x4D5307E6u, fetched, (int)k_title_server_limit, &fetched_count) != 0)
        fetched_count = 0;
    if (g_title_server_handle != 0) {
        CloseHandle(g_title_server_handle);
        g_title_server_handle = 0;
    }
    DWORD count = 0;
    for (; count < (DWORD)fetched_count && count < k_title_server_limit; count++) {
        XTITLE_SERVER_INFO &server = g_title_servers[count];
        memset(&server, 0, sizeof(server));
        server.inaServer.s_addr = fetched[count].address;
        server.dwFlags = fetched[count].flags;
        // an empty description matches every Bungie service (c_online_lsp_manager::service_type_in_list), as on the PC
        if (strcmp(fetched[count].description, "bungie") != 0) {
            memcpy(server.szServerInfo, fetched[count].description, sizeof(server.szServerInfo));
            server.szServerInfo[sizeof(server.szServerInfo) - 1] = 0;
        }
    }
    g_title_server_count = count;
    g_title_server_position = 0;
    g_title_server_items_per_call = items;
    g_title_server_handle = CreateEventA(0, TRUE, FALSE, 0);
    if (g_title_server_handle == 0)
        return ERROR_NOT_ENOUGH_MEMORY;
    *handle = g_title_server_handle;
    if (buffer_size)
        *buffer_size = items * sizeof(XTITLE_SERVER_INFO);
    char text[96];
    sprintf_s(text, sizeof(text), "x360: live: %u SlopBox Live title server(s) for the game", (unsigned)count);
    lan_host_log(text);
    return ERROR_SUCCESS;
}

extern "C" DWORD x360_title_server_enumerate(HANDLE handle, PVOID buffer, DWORD buffer_size, PDWORD items_returned,
    PXOVERLAPPED overlapped)
{
    if (handle == 0 || handle != g_title_server_handle)
        return XEnumerate(handle, buffer, buffer_size, items_returned, overlapped);
    DWORD count = 0, result = ERROR_NO_MORE_FILES;
    if (g_title_server_position < g_title_server_count) {
        count = buffer_size / (DWORD)sizeof(XTITLE_SERVER_INFO);
        if (count > g_title_server_items_per_call)
            count = g_title_server_items_per_call;
        if (count > g_title_server_count - g_title_server_position)
            count = g_title_server_count - g_title_server_position;
        result = count == 0 ? ERROR_INSUFFICIENT_BUFFER : ERROR_SUCCESS;
        if (count)
            memcpy(buffer, &g_title_servers[g_title_server_position], count * sizeof(XTITLE_SERVER_INFO));
        g_title_server_position += count;
    }
    if (items_returned)
        *items_returned = count;
    if (overlapped == 0)
        return result;
    // completed at once, as XAM completes an overlapped call: XGetOverlappedResult reads these
    overlapped->InternalHigh = count;
    overlapped->dwExtendedError = result == ERROR_SUCCESS ? S_OK : HRESULT_FROM_WIN32(result);
    MemoryBarrier();
    overlapped->InternalLow = result == ERROR_SUCCESS ? ERROR_SUCCESS : ERROR_FUNCTION_FAILED;
    if (overlapped->hEvent)
        SetEvent(overlapped->hEvent);
    return ERROR_IO_PENDING;
}

extern "C" INT WSAAPI XNetQosServiceLookup(DWORD, WSAEVENT, XNQOS **ppxnqos)
{
    static LONG s_logged;
    if (ppxnqos)
        *ppxnqos = 0;
    note_refused(&s_logged, "XNetQosServiceLookup");
    return WSAEACCES;
}

// The pregame lobby's start status and error (e_session_game_start_error), logged when they change, with
// HALO3_LIVE_LOG (unit-edits.json: gui_screen_pregame_lobby.cpp).
extern "C" const char *lan_host_getenv(const char *name);
extern "C" void x360_log_start_status(unsigned int status, unsigned int error)
{
    static int s_enabled = -1;
    static unsigned int s_status = 0xffffffffu, s_error = 0xffffffffu;
    if (s_enabled < 0) {
        const char *log = lan_host_getenv("HALO3_LIVE_LOG");
        s_enabled = log && log[0] && log[0] != '0' ? 1 : 0;
    }
    if (!s_enabled || (status == s_status && error == s_error))
        return;
    s_status = status;
    s_error = error;
    char text[96];
    sprintf_s(text, sizeof(text), "x360: live: lobby start status %u, error %u", status, error);
    lan_host_log(text);
}
