// The settings the port menu (upstream's Guide, port/sdk/xam/guide.c) shows on the Xbox 360, kept in
// game:\halo3_x360.ini under their HALO3_* names: the same file and names x360_config.cpp reads at start-up.
//
// On the PC these are port/sdk/runtime/port_config.c's, over halo3.ini. The console's settings are only the ones that
// mean something here: System Link, 4-player campaign co-op, and the keyboard and mouse ([input] and [bindings]). The
// menu's other PC rows (window, resolution, renderer, microphone) are taken out of its table (unit-edits.json). A
// binding is written as HALO3_BIND_<action key> = <inputs> ("HALO3_BIND_jump = space"), its value as halo3.ini writes
// it. Nothing here is locked: the ini is where a setting is set, the menu edits the same lines.
#include <xtl.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "x360_config.h"
extern "C" {
#include "runtime/port_config.h"
#include "input/kbm_bindings.h"
void lan_host_log(const char *text);
}

namespace {

const char k_ini_path[] = "game:\\halo3_x360.ini";
const unsigned k_file_max = 32768;

struct s_row {
    int setting;
    const char *variable;
    const char *fallback;   // the default
    int live;               // applies at once; else at the next start (restart pending once changed)
};

// [input]'s defaults are port_config.c's.
const s_row k_rows[] = {
    { PORT_SETTING_LAN, "HALO3_LAN", "1", 0 },
    { PORT_SETTING_COOP_4P, "HALO3_COOP_4P", "0", 0 },
    { PORT_SETTING_KBM_PRESET, "HALO3_KBM_PRESET", "modern", 1 },
    { PORT_SETTING_RAW_MOUSE, "HALO3_RAW_MOUSE", "1", 1 },
    { PORT_SETTING_MOUSE_SENSITIVITY, "HALO3_MOUSE_SENS", "1.0", 1 },
    { PORT_SETTING_MOUSE_ACCELERATION, "HALO3_MOUSE_ACCEL", "0.0", 1 },
    { PORT_SETTING_MOUSE_ZOOM_SENSITIVITY, "HALO3_MOUSE_ZOOM_SENS", "1.0", 1 },
    { PORT_SETTING_MOUSE_VEHICLE_SENSITIVITY, "HALO3_MOUSE_VEHICLE_SENS", "1.0", 1 },
    { PORT_SETTING_INVERT_MOUSE_Y, "HALO3_INVERT_MOUSE_Y", "0", 1 },
    { PORT_SETTING_CROUCH_HOLD, "HALO3_CROUCH_HOLD", "1", 1 },
};
const int k_row_count = sizeof(k_rows) / sizeof(k_rows[0]);

struct s_state {
    LONG ready;
    CRITICAL_SECTION lock;
    char value[k_row_count][32];
    char started[k_row_count][32];   // as this run started
    port_kbm_bindings bindings;
    char binding_variable[PORT_KBM_ACTION_COUNT][48];
    unsigned long revision;
};
s_state g_config;

const s_row *row_of(int setting, int *index)
{
    for (int i = 0; i < k_row_count; i++)
        if (k_rows[i].setting == setting) {
            if (index)
                *index = i;
            return &k_rows[i];
        }
    return 0;
}

void copy_value(char *to, unsigned capacity, const char *from)
{
    strncpy_s(to, capacity, from ? from : "", _TRUNCATE);
}

int same(const char *a, const char *b) { return _stricmp(a, b) == 0; }

// A value as the menu's rows have them: the flags "1" / "0" ("on", "true", "off" and "false" taken), the preset's
// name, a decimal with one or two places ("1.0", "2.5", "0.75").
int normalize(int setting, const char *value, char *out, unsigned capacity)
{
    char text[32];
    copy_value(text, sizeof(text), value);
    char *start = text;
    while (*start == ' ')
        start++;
    for (char *end = start + strlen(start); end > start && end[-1] == ' ';)
        *--end = 0;
    switch (setting) {
    case PORT_SETTING_KBM_PRESET: {
        const int preset = port_kbm_preset_of(start, (unsigned long)strlen(start));
        if (preset < 0)
            return 0;
        copy_value(out, capacity, port_kbm_preset_name(preset));
        return 1;
    }
    case PORT_SETTING_MOUSE_SENSITIVITY:
    case PORT_SETTING_MOUSE_ACCELERATION:
    case PORT_SETTING_MOUSE_ZOOM_SENSITIVITY:
    case PORT_SETTING_MOUSE_VEHICLE_SENSITIVITY: {
        char *end = 0;
        double number = strtod(start, &end);
        if (end == start)
            return 0;
        double low = setting == PORT_SETTING_MOUSE_ACCELERATION ? 0.0 : 0.1;
        double high = setting == PORT_SETTING_MOUSE_SENSITIVITY ? 10.0
                      : setting == PORT_SETTING_MOUSE_ACCELERATION ? 2.0 : 3.0;
        if (number < low || number > high)
            return 0;
        unsigned long hundredths = (unsigned long)(number * 100.0 + 0.5);
        if (hundredths % 10)
            sprintf_s(out, capacity, "%lu.%02lu", hundredths / 100, hundredths % 100);
        else
            sprintf_s(out, capacity, "%lu.%lu", hundredths / 100, hundredths / 10 % 10);
        return 1;
    }
    default:
        if (same(start, "1") || same(start, "on") || same(start, "true") || same(start, "yes"))
            copy_value(out, capacity, "1");
        else if (same(start, "0") || same(start, "off") || same(start, "false") || same(start, "no"))
            copy_value(out, capacity, "0");
        else
            return 0;
        return 1;
    }
}

void load(void)
{
    if (g_config.ready == 2)
        return;
    if (InterlockedCompareExchange(&g_config.ready, 1, 0) != 0) {
        while (g_config.ready != 2)
            Sleep(1);
        return;
    }
    InitializeCriticalSection(&g_config.lock);
    for (int i = 0; i < k_row_count; i++) {
        const char *set = x360_config(k_rows[i].variable);
        if (!set || !normalize(k_rows[i].setting, set, g_config.value[i], sizeof(g_config.value[i])))
            copy_value(g_config.value[i], sizeof(g_config.value[i]), k_rows[i].fallback);
        copy_value(g_config.started[i], sizeof(g_config.started[i]), g_config.value[i]);
    }
    int preset = port_kbm_preset_of(g_config.value[2], (unsigned long)strlen(g_config.value[2]));
    port_kbm_preset_bindings(preset < 0 ? PORT_KBM_PRESET_MODERN : preset, &g_config.bindings);
    for (int a = 0; a < PORT_KBM_ACTION_COUNT; a++) {
        sprintf_s(g_config.binding_variable[a], sizeof(g_config.binding_variable[a]), "HALO3_BIND_%s",
            port_kbm_action_key(a));
        const char *set = x360_config(g_config.binding_variable[a]);
        unsigned char codes[PORT_KBM_BINDS];
        if (set && port_kbm_parse(set, (unsigned long)strlen(set), codes))
            memcpy(g_config.bindings.codes[a], codes, sizeof(codes));
    }
    InterlockedExchange(&g_config.ready, 2);
}

float decimal(int setting)
{
    load();
    int index = 0;
    if (!row_of(setting, &index))
        return 1.0f;
    return (float)atof(g_config.value[index]);
}

int flag(int setting)
{
    load();
    int index = 0;
    return row_of(setting, &index) && g_config.value[index][0] == '1';
}

// One "NAME=value" line for each setting and binding that is not its default, or that the file has already.
struct s_line_out {
    char *text;
    unsigned size, capacity;
};
void put(s_line_out *out, const char *text, unsigned length)
{
    if (out->size + length >= out->capacity)
        return;
    memcpy(out->text + out->size, text, length);
    out->size += length;
    out->text[out->size] = 0;
}

} // namespace

extern "C" {

const char *port_config_path(void) { return "game:\\halo3_x360.ini"; }
const char *port_config_variable(int setting)
{
    const s_row *row = row_of(setting, 0);
    return row ? row->variable : "";
}
int port_config_live(int setting)
{
    const s_row *row = row_of(setting, 0);
    return row ? row->live : 1;
}
int port_config_locked(int) { return 0; }
const char *port_config_default(int setting)
{
    const s_row *row = row_of(setting, 0);
    return row ? row->fallback : "";
}
unsigned long port_config_value(int setting, char *out, unsigned long capacity)
{
    load();
    int index = 0;
    if (!row_of(setting, &index)) {
        if (capacity)
            out[0] = 0;
        return 0;
    }
    EnterCriticalSection(&g_config.lock);
    copy_value(out, capacity, g_config.value[index]);
    LeaveCriticalSection(&g_config.lock);
    return (unsigned long)strlen(out);
}
int port_config_restart_pending(int setting)
{
    load();
    int index = 0;
    const s_row *row = row_of(setting, &index);
    return row && !row->live && strcmp(g_config.value[index], g_config.started[index]) != 0;
}
int port_config_set(int setting, const char *value)
{
    load();
    int index = 0;
    if (!row_of(setting, &index))
        return -1;
    char text[32];
    if (!normalize(setting, value, text, sizeof(text)))
        return -1;
    EnterCriticalSection(&g_config.lock);
    const int changed = strcmp(text, g_config.value[index]) != 0;
    if (changed) {
        copy_value(g_config.value[index], sizeof(g_config.value[index]), text);
        g_config.revision++;
    }
    LeaveCriticalSection(&g_config.lock);
    return changed;
}
unsigned long port_config_revision(void) { load(); return g_config.revision; }

unsigned long port_config_save(void)
{
    load();
    // the file's text and the new one, on the heap only while saving (96 KB the console keeps free otherwise)
    char *s_old = (char *)HeapAlloc(GetProcessHeap(), 0, k_file_max + 1);
    char *s_new = (char *)HeapAlloc(GetProcessHeap(), 0, k_file_max * 2);
    if (!s_old || !s_new) {
        if (s_old) HeapFree(GetProcessHeap(), 0, s_old);
        if (s_new) HeapFree(GetProcessHeap(), 0, s_new);
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    DWORD old_size = 0;
    HANDLE file = CreateFileA(k_ini_path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
    if (file != INVALID_HANDLE_VALUE) {
        if (!ReadFile(file, s_old, k_file_max, &old_size, 0))
            old_size = 0;
        CloseHandle(file);
    }
    s_old[old_size] = 0;

    // what to write: every row and binding with its value now
    const int total = k_row_count + PORT_KBM_ACTION_COUNT;
    static const char *s_names[k_row_count + PORT_KBM_ACTION_COUNT];
    static char s_values[k_row_count + PORT_KBM_ACTION_COUNT][96];
    static int s_written[k_row_count + PORT_KBM_ACTION_COUNT];
    port_kbm_bindings preset_bindings;
    EnterCriticalSection(&g_config.lock);
    const int preset = port_kbm_preset_of(g_config.value[2], (unsigned long)strlen(g_config.value[2]));
    port_kbm_preset_bindings(preset < 0 ? PORT_KBM_PRESET_MODERN : preset, &preset_bindings);
    for (int i = 0; i < k_row_count; i++) {
        s_names[i] = k_rows[i].variable;
        copy_value(s_values[i], sizeof(s_values[i]), g_config.value[i]);
        s_written[i] = strcmp(g_config.value[i], k_rows[i].fallback) == 0;   // a default needs no new line
    }
    for (int a = 0; a < PORT_KBM_ACTION_COUNT; a++) {
        s_names[k_row_count + a] = g_config.binding_variable[a];
        port_kbm_format(g_config.bindings.codes[a], s_values[k_row_count + a], sizeof(s_values[0]));
        s_written[k_row_count + a] = memcmp(g_config.bindings.codes[a], preset_bindings.codes[a],
                                            sizeof(preset_bindings.codes[a])) == 0;
    }
    LeaveCriticalSection(&g_config.lock);

    s_line_out out = { s_new, 0, k_file_max * 2 };
    s_new[0] = 0;
    unsigned at = 0;
    while (at < old_size) {
        unsigned end = at;
        while (end < old_size && s_old[end] != '\n')
            end++;
        unsigned start = at;
        while (start < end && (s_old[start] == ' ' || s_old[start] == '\t'))
            start++;
        int replaced = 0;
        if (start < end && s_old[start] != '#' && s_old[start] != ';') {
            unsigned equals = start;
            while (equals < end && s_old[equals] != '=')
                equals++;
            unsigned name_end = equals;
            while (name_end > start && (s_old[name_end - 1] == ' ' || s_old[name_end - 1] == '\t'))
                name_end--;
            for (int i = 0; i < total && equals < end; i++) {
                if (strlen(s_names[i]) == name_end - start && memcmp(s_old + start, s_names[i], name_end - start) == 0) {
                    put(&out, s_names[i], (unsigned)strlen(s_names[i]));
                    put(&out, "=", 1);
                    put(&out, s_values[i], (unsigned)strlen(s_values[i]));
                    put(&out, end > at && s_old[end - 1] == '\r' ? "\r\n" : "\n", end > at && s_old[end - 1] == '\r' ? 2 : 1);
                    s_written[i] = 1;
                    replaced = 1;
                    break;
                }
            }
        }
        if (!replaced)
            put(&out, s_old + at, end < old_size ? end + 1 - at : end - at);
        at = end + 1;
    }
    if (out.size > 0 && s_new[out.size - 1] != '\n')
        put(&out, "\r\n", 2);
    int header = 0;
    for (int i = 0; i < total; i++) {
        if (s_written[i])
            continue;
        if (!header) {
            const char text[] = "# Set from the port menu (Back)\r\n";
            put(&out, text, sizeof(text) - 1);
            header = 1;
        }
        put(&out, s_names[i], (unsigned)strlen(s_names[i]));
        put(&out, "=", 1);
        put(&out, s_values[i], (unsigned)strlen(s_values[i]));
        put(&out, "\r\n", 2);
    }

    file = CreateFileA(k_ini_path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD failure = GetLastError();
        HeapFree(GetProcessHeap(), 0, s_old);
        HeapFree(GetProcessHeap(), 0, s_new);
        char text[120];
        sprintf_s(text, sizeof(text), "x360: port menu: %s cannot be written (error %lu)", k_ini_path, failure);
        lan_host_log(text);
        return failure;
    }
    DWORD written = 0;
    const BOOL ok = WriteFile(file, s_new, out.size, &written, 0);
    const DWORD error = ok ? 0 : GetLastError();
    FlushFileBuffers(file);
    CloseHandle(file);
    HeapFree(GetProcessHeap(), 0, s_old);
    HeapFree(GetProcessHeap(), 0, s_new);
    char text[120];
    sprintf_s(text, sizeof(text), "x360: port menu: settings saved to %s (%lu bytes)", k_ini_path, written);
    lan_host_log(text);
    return error;
}

PORT_MS_ABI int port_config_hd_text(void) { return 0; }   // the original fonts
int port_config_raw_mouse(void) { return flag(PORT_SETTING_RAW_MOUSE); }
float port_config_mouse_sensitivity(void) { return decimal(PORT_SETTING_MOUSE_SENSITIVITY); }
float port_config_mouse_acceleration(void) { return decimal(PORT_SETTING_MOUSE_ACCELERATION); }
float port_config_mouse_zoom_sensitivity(void) { return decimal(PORT_SETTING_MOUSE_ZOOM_SENSITIVITY); }
float port_config_mouse_vehicle_sensitivity(void) { return decimal(PORT_SETTING_MOUSE_VEHICLE_SENSITIVITY); }
int port_config_invert_mouse_y(void) { return flag(PORT_SETTING_INVERT_MOUSE_Y); }
int port_config_crouch_hold(void) { return flag(PORT_SETTING_CROUCH_HOLD); }
int port_config_kbm_preset(void)
{
    load();
    const int preset = port_kbm_preset_of(g_config.value[2], (unsigned long)strlen(g_config.value[2]));
    return preset < 0 ? PORT_KBM_PRESET_MODERN : preset;
}
void port_config_kbm_bindings(port_kbm_bindings *out)
{
    load();
    EnterCriticalSection(&g_config.lock);
    *out = g_config.bindings;
    LeaveCriticalSection(&g_config.lock);
}
int port_config_set_kbm_bindings(const port_kbm_bindings *bindings)
{
    load();
    int changed = 0;
    EnterCriticalSection(&g_config.lock);
    for (int a = 0; a < PORT_KBM_ACTION_COUNT; a++)
        if (memcmp(g_config.bindings.codes[a], bindings->codes[a], sizeof(bindings->codes[a])) != 0) {
            memcpy(g_config.bindings.codes[a], bindings->codes[a], sizeof(bindings->codes[a]));
            changed++;
        }
    if (changed)
        g_config.revision++;
    LeaveCriticalSection(&g_config.lock);
    return changed;
}
int port_config_apply_kbm_preset(int preset)
{
    load();
    port_kbm_bindings bindings;
    port_kbm_preset_bindings(preset, &bindings);
    int changed = port_config_set(PORT_SETTING_KBM_PRESET, port_kbm_preset_name(preset)) > 0;
    changed |= port_config_set_kbm_bindings(&bindings) > 0;
    return changed;
}

} // extern "C"
