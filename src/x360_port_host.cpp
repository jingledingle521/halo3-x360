// The PC port's host hooks (port_*), as the Xbox 360 answers them.
//
// The portable branches of the game units (docs/PORTABLE.md) ask their host a few questions the PC build answers from
// its settings, its window or its keyboard. On the console the answer is what the retail game did: the console's video
// mode, the original draw distance and split-screen reductions, a controller as the only input. Extensions the PC port
// added on top of the retail game (4-player co-op, keyboard and mouse) are off.
#include <xtl.h>
#include <string.h>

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
