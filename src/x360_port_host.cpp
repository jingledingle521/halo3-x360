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
