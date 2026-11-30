// The PC runtime's hooks that upstream's game code calls since 3363fe1, on the Xbox 360.
//
// The PC build answers these from its own runtime (port/sdk: the Vulkan renderer, keyboard and mouse, the in-game
// Guide, HD text, WASAPI audio). On the console the hardware, the XDK and the console's own Guide do those jobs, so
// each hook gives the console's answer: the native resolution and the original shadow maps, no frame interpolation,
// no keyboard or mouse, no HD text, the console's own Guide; the audio thread's wake signal and the campaign autosave's
// durable writes are real. The headers are upstream's own, so every signature is theirs.
#include <xtl.h>
#include <string.h>
#include <stdio.h>

#include "x360_config.h"
#include "runtime/port_abi.h"
#include "input/port_input.h"
#include "camera/camera_effect_interpolation.h"
extern "C" {   // C headers: the game and upstream's C sources reach these by their C names
#include "kernel/storage.h"
#include "audio/audio_host.h"
}

// ---- settings: the console's own --------------------------------------------------------------------------------

// The game's getenv: the HALO3_* switches, from halo3_x360.ini (x360_config.cpp).
extern "C" char *getenv(const char *name) { return (char *)x360_config(name); }

extern "C" unsigned int __cdecl port_config_shadow_resolution(void) { return 512; }   // the original shadow maps
extern "C" int port_config_resolution(unsigned long *, unsigned long *) { return 0; } // no custom size: native
extern "C" PORT_MS_ABI int port_config_splitscreen_symmetric_hud(void) { return 0; }  // retail TV overscan
extern "C" unsigned long port_d3d_frame_interpolation(void) { return 0; }             // no high-refresh frames
extern "C" unsigned long port_d3d_frames_between_ticks(void) { return 0; }
extern "C" unsigned int port_vk_config_revision(void) { return 0; }
extern "C" unsigned int port_vk_render_resolution_scale(void) { return 1; }
extern "C" void *port_get_slopbox_live_logo_texture(void) { return 0; }
extern "C" void guide_ingame_ui_render(void) {}   // the console's own Guide
extern "C" void guide_menu_update(void) {}
extern "C" void invite_lobby_update(void) {}
extern "C" int port_profile_user_is_guest(unsigned int) { return 0; }

// The PC's high-refresh frame blending (port/probe/extra/high_hz_interpolation.cpp) is off on the console (no frames
// between ticks), and its tick records are 4.6 MB of .bss: compiled in, that left the Waves effects too little memory
// on the console ("disc unreadable"). process_published_game_state calls it on every frame; the frame is drawn as
// published.
void render_interpolation_apply() {}

// The same file's sampler for tick-driven camera effects (damage shake: player_effects.cpp, observer.cpp). The PC
// blends the effect between the last two ticks for frames drawn between them; at the console's tick rate the effect
// is used as computed, as retail did. The samples are still kept, so the state stays what the PC's would be.
void s_camera_effect_interpolation::sample(long time, float, real_matrix4x3 *effect)
{
    if (!valid || time < tick) {
        valid = true;
        tick = previous_tick = time;
    } else if (time != tick) {
        previous_tick = tick;
        previous = current;
        tick = time;
    }
    current = *effect;
}

// ---- HD text: the original glyphs ---------------------------------------------------------------------------------

struct s_port_ui_hd_glyph;
union real_rectangle2d;
struct D3DTexture;
bool port_ui_hd_text_enabled() { return false; }
bool port_ui_hd_text_prepare_atlas() { return false; }
void port_ui_hd_text_reserve_atlases() {}

// ---- keyboard and mouse: none -------------------------------------------------------------------------------------

extern "C" {
PORT_MS_ABI int port_input_mouse_aiming(unsigned int) { return 0; }
PORT_MS_ABI int port_input_mouse_look(unsigned int, float *right_radians, float *up_radians)
{
    if (right_radians) *right_radians = 0.0f;
    if (up_radians) *up_radians = 0.0f;
    return 0;
}
PORT_MS_ABI int port_input_keyboard_trace(void) { return 0; }
// "Returns 0, with everything zero": the game reads *out either way (input_abstraction_update_keyboard), and stack
// garbage there held the fire button down.
PORT_MS_ABI int port_input_keyboard_actions(unsigned int, port_input_kbm_state *out)
{
    if (out)
        memset(out, 0, sizeof(*out));
    return 0;
}
PORT_MS_ABI int port_input_keyboard_diag_preset(int) { return -1; }
PORT_MS_ABI void port_input_keyboard_report_game(int) {}
PORT_MS_ABI void port_input_keyboard_report_player(unsigned, int) {}
PORT_MS_ABI void port_input_keyboard_report_zoom(int) {}
PORT_MS_ABI void port_input_keyboard_trace_actions(unsigned int, unsigned int, const unsigned char *, int) {}
}

// ---- the audio thread's wake signal (xaudio_engine.cpp waits on it between frames) --------------------------------

namespace {
HANDLE g_audio_wake;
volatile LONG g_audio_wake_seq;
}

extern "C" {
void port_audio_host_wake_init(void)
{
    if (!g_audio_wake)
        g_audio_wake = CreateEvent(0, TRUE, FALSE, 0);
}
void port_audio_host_wake_close(void)
{
    if (g_audio_wake) {
        CloseHandle(g_audio_wake);
        g_audio_wake = 0;
    }
}
unsigned port_audio_host_wake_seq(void) { return (unsigned)g_audio_wake_seq; }
void port_audio_host_wake_signal(void)
{
    InterlockedIncrement(&g_audio_wake_seq);
    if (g_audio_wake)
        SetEvent(g_audio_wake);
}
void port_audio_host_wake_wait(unsigned seq, unsigned timeout_ms)
{
    // wait until the sequence moves past `seq`, or the timeout
    if ((unsigned)g_audio_wake_seq != seq || !g_audio_wake) {
        if (!g_audio_wake)
            Sleep(timeout_ms < 1 ? 1 : timeout_ms);
        return;
    }
    ResetEvent(g_audio_wake);
    if ((unsigned)g_audio_wake_seq == seq)
        WaitForSingleObject(g_audio_wake, timeout_ms);
}
void *PORT_MS_ABI port_audio_thread_boost(void) { return 0; }   // the console's audio thread placement is fixed
void PORT_MS_ABI port_audio_thread_unboost(void *) {}
}

// ---- the campaign autosave's durable writes ------------------------------------------------------------------------
// Xbox paths ("cache1:\...", "game:\...") as the game names them; 0 on success, as the PC's storage.c.

extern "C" unsigned int PORT_MS_ABI port_storage_write_file_durable(const char *xbox_path, const void *data, unsigned int size)
{
    HANDLE file = CreateFileA(xbox_path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (file == INVALID_HANDLE_VALUE)
        return GetLastError() ? GetLastError() : 1;
    DWORD written = 0;
    BOOL ok = WriteFile(file, data, size, &written, 0) && written == size && FlushFileBuffers(file);
    CloseHandle(file);
    return ok ? 0 : (GetLastError() ? GetLastError() : 1);
}

extern "C" unsigned int PORT_MS_ABI port_storage_rename_replace(const char *xbox_from, const char *xbox_to)
{
    DeleteFileA(xbox_to);
    return MoveFileA(xbox_from, xbox_to) ? 0 : (GetLastError() ? GetLastError() : 1);
}
