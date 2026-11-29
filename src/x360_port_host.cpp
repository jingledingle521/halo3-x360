// The PC port's host hooks (port_*), as the Xbox 360 answers them.
//
// The portable branches of the game units (docs/PORTABLE.md) ask their host a few questions the PC build answers from
// its settings, its window or its keyboard. On the console the answer is what the retail game did: the console's video
// mode, the original draw distance and split-screen reductions, a controller as the only input. Extensions the PC port
// added on top of the retail game (4-player co-op, keyboard and mouse) are off.
#include <xtl.h>
#include <string.h>
#include <stdlib.h>

#include "x360_config.h"

extern "C" {

// Vertical blanks per second of the current video mode (the rasterizer paces its frame timing on it).
unsigned long port_d3d_vertical_blank_rate(void)
{
    XVIDEO_MODE mode;
    memset(&mode, 0, sizeof(mode));
    XGetVideoMode(&mode);
    return mode.RefreshRate >= 1.0f ? (unsigned long)(mode.RefreshRate + 0.5f) : 60;
}

// 1 original, 2 high, 4 ultra (PC settings).
float port_config_draw_distance(void) { return 1.0f; }

// 0: the console's split-screen reductions.
int port_config_splitscreen_full_quality(void) { return 0; }

// The PC port's four-player co-operative campaign; the retail game's co-op on the console.
int port_coop_4p_enabled(void)
{
    const char *value = x360_config("HALO3_COOP_4P");
    return value && value[0] == '1';
}

// Keyboard and mouse: never the last input source on the console, no labels, no text-entry context.
int port_input_last_source_is_kbm(void) { return 0; }
unsigned port_input_keyboard_context(void) { return 0; }
int port_input_kbm_action_label(int kbm_action, char *out, unsigned int out_size)
{
    (void)kbm_action;
    if (out && out_size)
        out[0] = 0;
    return 0;
}

// Gamerscore the profile earned: no achievement backend without Xbox Live.
long port_achievements_earned_gamerscore(long user_index)
{
    (void)user_index;
    return 0;
}

}

// ---- restricted memory mirror copies ----------------------------------------------------------------------------
// The game copies its restricted memory regions (the game state mirrored between the main and render threads) in
// 128-byte blocks: `size` is a multiple of 128 and the buffers do not overlap. Retail used the XDK's cache-line copy
// loops; the PC port uses memcpy (port/sdk/kernel/xapi_system.c). The console takes the XDK's 128-byte copy when both
// sides are 128-byte aligned.
extern "C" int restricted_memory_copy_aligned_blocks(void *destination, const void *source, unsigned int size)
{
    if ((((unsigned)destination | (unsigned)source) & 127) == 0)
        XMemCpy128(destination, source, size);
    else
        memcpy(destination, source, size);
    return 0;
}

extern "C" int restricted_memory_copy_unaligned_blocks(void *destination, const void *source, unsigned int size)
{
    memcpy(destination, source, size);
    return 0;
}

// ---- scripted input (HALO3_INPUT_SCRIPT, the PC port's format) --------------------------------------------------
// HALO3_INPUT_SCRIPT in halo3_x360.ini: "<ms>:<button>[@<controller>][:<hold ms>],..." as upstream's PC port reads it
// (port/sdk/input/keyboard_mouse.c): presses of a gamepad at fixed times after the first poll, held 150 ms unless the
// entry says otherwise, buttons named as the PC script's keys: up down left right (D-pad), space (A), return (Start),
// backspace / escape (B), e (X), 1 (Y), q (LB), f / v (RB), tab / f1 (Back), control / c (left thumb), z (right
// thumb), w a s d (left stick), i j k l (right stick), g / lt (left trigger), rt (right trigger). The window entries
// ("<ms>:<what>=<value>") are the PC window's and are skipped. The same script drives both clients, so a test (boot
// into a map, walk a menu) runs the same way on PC and on the console. thunks.txt sends XInputGetState here.
extern "C" DWORD WINAPI XamInputGetState(DWORD user, DWORD flags, PXINPUT_STATE state);

namespace {
struct s_script_entry { unsigned long at, hold; WORD buttons; char trigger, stick; unsigned char user; };
enum { k_script_max = 256 };
s_script_entry g_script[k_script_max];
int g_script_count = -1;
unsigned long g_script_start;
unsigned g_script_users;

struct s_script_key { const char *name; WORD buttons; char trigger; char stick; };
const s_script_key k_script_keys[] = {
    { "up", XINPUT_GAMEPAD_DPAD_UP, 0, 0 }, { "down", XINPUT_GAMEPAD_DPAD_DOWN, 0, 0 },
    { "left", XINPUT_GAMEPAD_DPAD_LEFT, 0, 0 }, { "right", XINPUT_GAMEPAD_DPAD_RIGHT, 0, 0 },
    { "space", XINPUT_GAMEPAD_A, 0, 0 }, { "return", XINPUT_GAMEPAD_START, 0, 0 },
    { "backspace", XINPUT_GAMEPAD_B, 0, 0 }, { "escape", XINPUT_GAMEPAD_B, 0, 0 },
    { "e", XINPUT_GAMEPAD_X, 0, 0 }, { "1", XINPUT_GAMEPAD_Y, 0, 0 },
    { "q", XINPUT_GAMEPAD_LEFT_SHOULDER, 0, 0 }, { "f", XINPUT_GAMEPAD_RIGHT_SHOULDER, 0, 0 },
    { "v", XINPUT_GAMEPAD_RIGHT_SHOULDER, 0, 0 }, { "tab", XINPUT_GAMEPAD_BACK, 0, 0 }, { "f1", XINPUT_GAMEPAD_BACK, 0, 0 },
    { "control", XINPUT_GAMEPAD_LEFT_THUMB, 0, 0 }, { "c", XINPUT_GAMEPAD_LEFT_THUMB, 0, 0 },
    { "z", XINPUT_GAMEPAD_RIGHT_THUMB, 0, 0 },
    { "g", 0, 'l', 0 }, { "lt", 0, 'l', 0 }, { "rt", 0, 'r', 0 },
    { "w", 0, 0, 'w' }, { "a", 0, 0, 'a' }, { "s", 0, 0, 's' }, { "d", 0, 0, 'd' },
    { "i", 0, 0, 'i' }, { "j", 0, 0, 'j' }, { "k", 0, 0, 'k' }, { "l", 0, 0, 'l' },
};

void script_parse(void)
{
    g_script_count = 0;
    const char *text = x360_config("HALO3_INPUT_SCRIPT");
    while (text && *text && g_script_count < k_script_max) {
        const char *end = strchr(text, ',');
        size_t length = end ? (size_t)(end - text) : strlen(text);
        char entry[64];
        if (length < sizeof(entry)) {
            memcpy(entry, text, length);
            entry[length] = 0;
            char *colon = strchr(entry, ':');
            if (colon && !strchr(entry, '=')) {
                *colon = 0;
                char *key = colon + 1;
                unsigned long hold = 150;
                char *hold_text = strchr(key, ':');
                if (hold_text) { *hold_text = 0; hold = strtoul(hold_text + 1, 0, 10); }
                unsigned char user = 0;
                char *at = strchr(key, '@');
                if (at) { *at = 0; user = (unsigned char)(atoi(at + 1) & 3); }
                for (int k = 0; k < (int)(sizeof(k_script_keys) / sizeof(k_script_keys[0])); k++) {
                    if (_stricmp(key, k_script_keys[k].name) == 0) {
                        s_script_entry *e = &g_script[g_script_count++];
                        e->at = strtoul(entry, 0, 10);
                        e->hold = hold;
                        e->buttons = k_script_keys[k].buttons;
                        e->trigger = k_script_keys[k].trigger;
                        e->stick = k_script_keys[k].stick;
                        e->user = user;
                        g_script_users |= 1u << user;
                        break;
                    }
                }
            }
        }
        text = end ? end + 1 : 0;
    }
    if (g_script_count)
        g_script_users |= 1;   // a script always has a controller 0 (an unplugged one pauses a campaign)
}
}

extern "C" DWORD WINAPI x360_input_get_state(DWORD user, PXINPUT_STATE state)
{
    if (g_script_count < 0)
        script_parse();
    DWORD result = XamInputGetState(user, 1, state);
    if (g_script_count == 0 || user > 3 || !(g_script_users & (1u << user)))
        return result;
    if (result != ERROR_SUCCESS)
        memset(state, 0, sizeof(*state));
    if (g_script_start == 0)
        g_script_start = GetTickCount() | 1;
    unsigned long now = GetTickCount() - g_script_start;
    for (int i = 0; i < g_script_count; i++) {
        const s_script_entry *e = &g_script[i];
        if (e->user != user || now < e->at || now >= e->at + e->hold)
            continue;
        state->Gamepad.wButtons |= e->buttons;
        if (e->trigger == 'l') state->Gamepad.bLeftTrigger = 255;
        if (e->trigger == 'r') state->Gamepad.bRightTrigger = 255;
        switch (e->stick) {
        case 'w': state->Gamepad.sThumbLY = 32767; break;
        case 's': state->Gamepad.sThumbLY = -32768; break;
        case 'a': state->Gamepad.sThumbLX = -32768; break;
        case 'd': state->Gamepad.sThumbLX = 32767; break;
        case 'i': state->Gamepad.sThumbRY = 32767; break;
        case 'k': state->Gamepad.sThumbRY = -32768; break;
        case 'j': state->Gamepad.sThumbRX = -32768; break;
        case 'l': state->Gamepad.sThumbRX = 32767; break;
        }
    }
    state->dwPacketNumber = now;
    return ERROR_SUCCESS;
}
