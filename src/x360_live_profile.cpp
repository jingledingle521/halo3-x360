// The PC port's profile and invite hooks that upstream's Live client (port/sdk/online/live.c) calls, answered from the
// console's own sign-in (XUser*). On the PC, xam.c's profiles back these; on the console the system's profiles do: the
// gamertag signed in on each controller is the name live.c signs in to the online service with.
#include <xtl.h>
#include <string.h>
#include <stdio.h>

extern "C" {
#include "xam/xam_profile.h"
void lan_host_log(const char *text);
}

namespace {
// A new value each time a controller's sign-in changes (port_profile_user_info.serial: live.c reloads on a change).
DWORD g_seen_xuid_low[4];
unsigned int g_serial[4];
}

extern "C" int port_profile_user(unsigned long user_index, port_profile_user_info *info)
{
    memset(info, 0, sizeof(*info));
    if (user_index >= 4 || XUserGetSigninState(user_index) == eXUserSigninState_NotSignedIn)
        return 0;
    XUSER_SIGNIN_INFO signin;
    if (XUserGetSigninInfo(user_index, XUSER_GET_SIGNIN_INFO_OFFLINE_XUID_ONLY, &signin) != ERROR_SUCCESS)
        return 0;
    const bool guest = (signin.dwInfoFlags & XUSER_INFO_FLAG_GUEST) != 0;
    info->xuid = signin.xuid;
    info->kind = guest ? PORT_SIGNIN_GUEST : PORT_SIGNIN_PROFILE;
    info->profile = user_index;
    info->sponsor = signin.dwSponsorUserIndex;
    info->guest_number = signin.dwGuestNumber;
    if ((DWORD)signin.xuid != g_seen_xuid_low[user_index] || g_serial[user_index] == 0) {
        g_seen_xuid_low[user_index] = (DWORD)signin.xuid;
        g_serial[user_index]++;
    }
    info->serial = g_serial[user_index];
    char name[XUSER_NAME_SIZE];
    if (XUserGetName(user_index, name, sizeof(name)) == ERROR_SUCCESS) {
        strncpy_s(info->name, sizeof(info->name), name, _TRUNCATE);
    }
    return 1;
}

// "<sponsor> (<n>)", the sponsor's gamertag shortened (never the suffix) so the whole fits 15 characters.
extern "C" void port_profile_guest_name(const char *sponsor, unsigned long guest_number,
    char name[PORT_PROFILE_GAMERTAG_MAX + 1])
{
    char suffix[8];
    sprintf_s(suffix, sizeof(suffix), " (%lu)", guest_number);
    size_t room = PORT_PROFILE_GAMERTAG_MAX - strlen(suffix);
    size_t length = strlen(sponsor);
    if (length > room)
        length = room;
    memcpy(name, sponsor, length);
    strcpy_s(name + length, PORT_PROFILE_GAMERTAG_MAX + 1 - length, suffix);
}

// ---- signing in at start-up -----------------------------------------------------------------------------------
// On the PC, xam.c signs in to the online service when a profile signs in. On the console, once the network is up
// (lan_host_startup) and only when halo3_x360.ini names a server (HALO3_LIVE_SERVER), a thread waits for a profile on
// controller 1 and signs it in with its gamertag; the result is logged. The port menu will offer it by hand.

extern "C" {
#include "online/live.h"
}

namespace {
DWORD WINAPI live_autostart_thread(void *)
{
    while (XUserGetSigninState(0) == eXUserSigninState_NotSignedIn)
        Sleep(1000);
    char name[XUSER_NAME_SIZE] = "";
    XUserGetName(0, name, sizeof(name));
    char text[200];
    sprintf_s(text, sizeof(text), "x360: live: signing in %s", name);
    lan_host_log(text);
    int result = port_live_startup();
    port_live_auth_result auth;
    memset(&auth, 0, sizeof(auth));
    port_live_user_auth_result(0, port_live_user_generation(0), &auth);
    sprintf_s(text, sizeof(text), "x360: live: sign-in %s (status %d%s%s), xuid %016I64x", result == 0 ? "ok" : "failed",
        (int)auth.status, auth.detail[0] ? ": " : "", auth.detail, port_live_xuid());
    lan_host_log(text);
    return 0;
}
}

extern "C" void x360_live_autostart(void)
{
    static LONG s_started;
    if (InterlockedExchange(&s_started, 1) != 0 || !port_live_enabled())
        return;
    HANDLE thread = CreateThread(0, 128 * 1024, live_autostart_thread, 0, 0, 0);   // room for TLS (x360_tls.cpp)
    if (thread)
        CloseHandle(thread);
}
