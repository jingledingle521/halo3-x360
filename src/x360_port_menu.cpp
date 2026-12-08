// The port menu on the Xbox 360: upstream's in-game Guide (port/sdk/xam/guide.c, drawn by
// port/probe/extra/guide_ingame_ui.cpp), opened with the Back button.
//
// On the PC the Guide button opens it, because the PC has no system Guide: it has the profiles, achievements and
// friends a console's Guide has, and the port's own pages (SlopBox Live, lobby codes, the settings). On the console the
// Guide button belongs to the system, so the port's pages come up on Back instead, and only while the game is in its
// menus (the main menu and the lobbies): in a game Back is the scoreboard. While the menu shows, the controller that
// opened it drives it and the game reads every controller as idle; Back or B on its first page closes it, and what was
// held then stays hidden from the game until it is let go.
//
// The rest are the answers the menu needs from the system, given by the console's own: its profiles (XUser*, signed in
// with the system's Guide), no clipboard (a lobby code shows on its page to read out), no window of its own.
#include <xtl.h>
#include <string.h>
#include <stdio.h>

#include "game/game_state_accessors.h"
extern "C" {
#include "xam/guide.h"
#include "xam/guide_host.h"
#include "xam/guide_ingame.h"
#include "xam/xam_ui.h"
#include "xam/xam_profile.h"
#include "xam/clipboard.h"
#include "runtime/hd_font.h"
#include "runtime/port_runtime.h"
#include "runtime/port_window.h"
#include "input/port_input.h"
void lan_host_log(const char *text);
}

// The game's s_xinput_state (include/input/input_xinput.h, which cannot be included beside xtl.h): XINPUT_STATE.
struct s_xinput_state {
    unsigned long packet_number;
    unsigned short buttons;
    unsigned char left_trigger;
    unsigned char right_trigger;
    short left_x, left_y, right_x, right_y;
};

namespace {

const unsigned short k_button_back = 0x0020;
const unsigned short k_button_guide = 0x0400;   // the Guide button as guide.c reads it: closes the menu

LONG g_open;                       // port_xam_guide_begin .. end
unsigned int g_last_used;          // the controller whose buttons changed last
unsigned short g_previous[4];      // each controller's buttons at its last poll
int g_hidden[4];                   // the menu has (or had, until let go) this controller's input

bool idle(const s_xinput_state *input)
{
    const short dead = 8689;
    return input->buttons == 0 && input->left_trigger < 30 && input->right_trigger < 30 &&
           input->left_x < dead && input->left_x > -dead && input->left_y < dead && input->left_y > -dead &&
           input->right_x < dead && input->right_x > -dead && input->right_y < dead && input->right_y > -dead;
}

// The game is in its menus (the main menu's shell, its lobbies), or between maps: Back is not the scoreboard there.
bool in_menus()
{
    game_globals_storage *globals = tls_game_globals();
    return globals == 0 || !game_in_progress(globals) || game_is_ui_shell();
}

} // namespace

// ---- the controllers (input_xinput_update_gamepad, after each XInputGetState: unit-edits.json) -----------------

extern "C" void x360_port_menu_input(unsigned long user, unsigned long status, s_xinput_state *input)
{
    if (user >= 4)
        return;
    if (status != ERROR_SUCCESS) {
        g_previous[user] = 0;
        g_hidden[user] = 0;
        guide_controller_lost(user);
        return;
    }
    const unsigned short buttons = input->buttons;
    const bool back_pressed = (buttons & k_button_back) != 0 && (g_previous[user] & k_button_back) == 0;
    if (buttons != g_previous[user] && buttons != 0)
        g_last_used = (unsigned int)user;
    g_previous[user] = buttons;
    if (guide_showing()) {
        unsigned short pad = buttons;
        if (pad & k_button_back)
            pad = (unsigned short)((pad & ~k_button_back) | k_button_guide);
        guide_controller(user, pad, input->left_trigger, input->right_trigger, input->left_x, input->left_y);
        g_hidden[user] = 1;
    } else if (back_pressed && in_menus() && guide_button(user)) {
        g_hidden[user] = 1;
    }
    if (g_hidden[user]) {
        if (guide_showing() || !idle(input)) {
            const unsigned long packet = input->packet_number;
            memset(input, 0, sizeof(*input));
            input->packet_number = packet;
        } else {
            g_hidden[user] = 0;
        }
    }
}

// Whether the bottom hint ("Back: Port Menu") shows: in the menus, the menu closed (guide_ingame_ui.cpp).
extern "C" int x360_port_menu_hint(void)
{
    return !guide_showing() && in_menus();
}

extern "C" {

// ---- the guide's host: no window of its own, threads ---------------------------------------------------------

int guide_host_show(unsigned long) { return 0; }
void guide_host_wake(void) {}

namespace {
struct s_thread_start {
    void (*entry)(void *);
    void *argument;
};
DWORD WINAPI thread_trampoline(void *parameter)
{
    s_thread_start start = *(s_thread_start *)parameter;
    HeapFree(GetProcessHeap(), 0, parameter);
    start.entry(start.argument);
    return 0;
}
}

int guide_host_thread_start(void (*entry)(void *argument), void *argument)
{
    s_thread_start *start = (s_thread_start *)HeapAlloc(GetProcessHeap(), 0, sizeof(s_thread_start));
    if (!start)
        return 0;
    start->entry = entry;
    start->argument = argument;
    HANDLE thread = CreateThread(0, 128 * 1024, thread_trampoline, start, 0, 0);   // room for TLS (x360_tls.cpp)
    if (!thread) {
        HeapFree(GetProcessHeap(), 0, start);
        return 0;
    }
    CloseHandle(thread);
    return 1;
}

__UINTPTR_TYPE__ port_window_native_window(void) { return 0; }

// ---- XAM's side: the menu's dialog -------------------------------------------------------------------------------

int port_xam_guide_begin(void) { return InterlockedCompareExchange(&g_open, 1, 0) == 0; }
void port_xam_guide_end(void) { InterlockedExchange(&g_open, 0); }
int port_xam_guide_pulse(void) { return 1; }
void port_xam_signin_changed(unsigned long) {}   // the system's Guide signs profiles in and out
void port_xam_invite_accepted(unsigned long user_index)
{
    char text[120];
    sprintf_s(text, sizeof(text), "x360: port menu: user %lu accepted a game invite (joining is not wired up yet)",
        user_index);
    lan_host_log(text);
}
PORT_MS_ABI unsigned int port_xam_last_used_controller(void) { return g_last_used; }
int port_xam_controller_connected(unsigned long user)
{
    XINPUT_CAPABILITIES capabilities;
    return user < 4 && XInputGetCapabilities(user, XINPUT_FLAG_GAMEPAD, &capabilities) == ERROR_SUCCESS;
}

// ---- the console's profiles (signed in with the system's Guide) ------------------------------------------------

PORT_MS_ABI int port_profile_signed_in(unsigned int user_index)
{
    return user_index < 4 && XUserGetSigninState(user_index) != eXUserSigninState_NotSignedIn;
}
PORT_MS_ABI unsigned int port_profile_user_serial(unsigned int user_index)
{
    port_profile_user_info info;
    return port_profile_user(user_index, &info) ? info.serial : 0;
}
PORT_MS_ABI int port_profile_user_owns_xuid(unsigned int user_index, unsigned long long xuid)
{
    port_profile_user_info info;
    if (!port_profile_user(user_index, &info))
        return 0;
    if (info.xuid == xuid)
        return 1;
    XUID online = 0;
    return XUserGetXUID(user_index, &online) == ERROR_SUCCESS && online == xuid;
}
// Signing in, out and creating profiles is the system Guide's: the menu does not offer it (unit-edits.json).
unsigned long port_profile_sign_in(unsigned long, unsigned long, unsigned long *changed)
{
    if (changed)
        *changed = 0;
    return ERROR_NOT_SUPPORTED;
}
unsigned long port_profile_sign_in_guest(unsigned long, unsigned long *changed)
{
    if (changed)
        *changed = 0;
    return ERROR_NOT_SUPPORTED;
}
unsigned long port_profile_sign_out(unsigned long, unsigned long *changed)
{
    if (changed)
        *changed = 0;
    return ERROR_NOT_SUPPORTED;
}
long port_profile_guest_sponsor(unsigned long) { return -1; }
unsigned long port_profile_count(void) { return 0; }
int port_profile_get(unsigned long, char gamertag[PORT_PROFILE_GAMERTAG_MAX + 1], unsigned long long *xuid)
{
    gamertag[0] = 0;
    if (xuid)
        *xuid = 0;
    return 0;
}
long port_profile_signed_in_on(unsigned long) { return -1; }
// 1 to 15 letters, digits or spaces, starting with a letter (guide.c's rule for a gamertag).
int port_profile_gamertag_valid(const char *gamertag)
{
    size_t length = gamertag ? strlen(gamertag) : 0;
    if (length == 0 || length > PORT_PROFILE_GAMERTAG_MAX)
        return 0;
    if (!((gamertag[0] >= 'a' && gamertag[0] <= 'z') || (gamertag[0] >= 'A' && gamertag[0] <= 'Z')))
        return 0;
    for (size_t i = 0; i < length; i++) {
        const char c = gamertag[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' '))
            return 0;
    }
    return 1;
}
unsigned long port_profile_create_error(const char *) { return ERROR_NOT_SUPPORTED; }
unsigned long port_profile_create(const char *, unsigned long *index)
{
    if (index)
        *index = 0;
    return ERROR_NOT_SUPPORTED;
}
void port_profile_suggest_gamertag(char gamertag[PORT_PROFILE_GAMERTAG_MAX + 1]) { gamertag[0] = 0; }

// Achievements are the system Guide's.
PORT_MS_ABI unsigned int port_guide_achievements(unsigned int, guide_achievement *, unsigned int) { return 0; }
PORT_MS_ABI int port_spa_image_get(unsigned int, const void **out_data, unsigned int *out_size)
{
    *out_data = 0;
    *out_size = 0;
    return 0;
}

// ---- no clipboard, no HD fonts, no closing the game from the menu ----------------------------------------------

int port_clipboard_set(const char *) { return 0; }
int port_clipboard_get(char *text, unsigned long capacity)
{
    if (capacity)
        text[0] = 0;
    return 0;
}
PORT_MS_ABI int port_hd_font_available(void) { return 0; }
PORT_MS_ABI int port_hd_font_glyph(e_port_hd_font_family, uint32_t, uint32_t, s_port_hd_glyph *, uint8_t *, uint32_t) { return 0; }
PORT_MS_ABI int port_hd_font_metrics(e_port_hd_font_family, uint32_t, int32_t *, int32_t *, int32_t *) { return 0; }
void port_exit_flush(void) {}
void PORT_MS_ABI port_exit(int) { XLaunchNewImage(XLAUNCH_KEYWORD_DEFAULT_APP, 0); }

// The keyboard and mouse's reader is still to come on the console: these note which one the player used last.
PORT_MS_ABI void port_input_note_gamepad_activity(void) {}
PORT_MS_ABI void port_input_note_kbm_activity(void) {}

} // extern "C"

// No PNG decoder on the console (port/sdk/d3d/d3dx_decode.cpp is the PC's): the menu's pictures (the SlopBox Live
// logo, the toasts' icons) are left out rather than drawn. Without this the link stub stopped the title the first time
// the main menu drew the logo.
struct s_port_image_info;
int port_image_decode(const void *, uint32_t, s_port_image_info *, uint32_t **out_pixels)
{
    if (out_pixels)
        *out_pixels = 0;
    return 0;
}
