// PC-only features upstream added in v0.9 and v0.10 (2026-12), as the Xbox 360 answers them: not available.
//
// The game units' portable branches now call into the PC's Start menu settings, keycap glyphs for keyboard prompts,
// HD map icons, release-notes toasts and Vulkan anti-aliasing. Those live in upstream's PC runtime
// (port/sdk/runtime/start_menu_settings.c, port/sdk/input/keyboard_mouse.c, keycap.c, kbm_context.c, port_config.c,
// port/sdk/d3d/*), which the console doesn't compile. Each answer here is the one that leaves the retail behaviour:
// no PC settings categories, no keyboard prompts, the original map icons, no toast. Without them the link would
// fill these names with stubs, and a stub stops the title the first time it's called.
#include <xtl.h>

class c_gui_screen_widget;
struct D3DDevice;
struct rectangle2d;

extern "C" {

// ---- Start menu PC settings (port_start_menu_settings.h) ------------------------------------------------------
typedef struct port_settings_category port_settings_category;
const port_settings_category *port_settings_categories(int *count)
{
    if (count)
        *count = 0;
    return 0;
}
int port_settings_is_pane(int) { return 0; }
void port_settings_reset_defaults(void) {}
int port_settings_controller_rumble_enabled(void) { return 1; }   // the controller's own rumble setting stands
int port_settings_controller_rumble_locked(void) { return 1; }
int port_settings_toggle_controller_rumble(void) { return 0; }
int port_release_toast_consume(char *title_out, unsigned int title_cap, char *message_out, unsigned int message_cap)
{
    if (title_out && title_cap)
        title_out[0] = 0;
    if (message_out && message_cap)
        message_out[0] = 0;
    return 0;
}
void port_release_toast_mark_seen(void) {}

// ---- keyboard and mouse prompts (port_input.h, kbm_context.h, keycap.h) ----------------------------------------
// The keyboard is never the last input source here (src/x360_port_host.cpp), so these are asked only for labels.
const char *port_input_guide_button_label(int, unsigned) { return ""; }
const char *port_input_kbm_control_label(unsigned) { return ""; }
int port_input_kbm_stick_label(int, char *out, unsigned capacity)
{
    if (out && capacity)
        out[0] = 0;
    return 0;
}
void port_input_keyboard_report(int, unsigned, int) {}
int port_input_keyboard_role(void) { return 0; }
unsigned port_input_take_editor_presses(long) { return 0; }
unsigned port_kbm_guide_button(int, int) { return 0; }   // no Guide button for this key
unsigned port_keycap_character(const char *, int) { return 0; }   // no keycap glyph: the label is drawn as text
const void *port_keycap_record(unsigned, int) { return 0; }

// ---- graphics ---------------------------------------------------------------------------------------------------
int port_hd_map_icon_read(const char *, void **out_data, unsigned int *out_size)   // the map's own icon
{
    if (out_data)
        *out_data = 0;
    if (out_size)
        *out_size = 0;
    return 0;
}
void port_hd_map_icon_free(void *) {}
void port_vk_apply_antialiasing(int, int, int, int) {}
bool port_d3d_get_scissor(D3DDevice *, rectangle2d *) { return false; }

} // extern "C"

// The Start menu asks for a PC settings pane only by a name port_settings_is_pane accepted, which is none here.
c_gui_screen_widget *port_allocate_settings_pane(long) { return 0; }
