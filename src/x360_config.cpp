// Settings for the Xbox 360 build.
//
// Upstream's portable sources read their switches from environment variables (HALO3_LAN_PEER, HALO3_LAN_PORT, ...).
// The console has no environment, so the same names are read from a text file next to the game:
//
//     game:\halo3_x360.ini      one NAME=value per line; lines starting with # or ; are comments
//
// A name the file does not set has the default below, or none. Nothing here has been run on hardware yet.
#include <xtl.h>
#include <string.h>

#include "x360_config.h"

namespace {

// The file is read into one buffer and each setting points into it (names and values ended in place), so a value
// can be as long as its line (HALO3_INPUT_SCRIPT lines are long) without a fixed slot per setting: the table was
// 32 x 2 KB slots (65 KB of the console's memory, docs/MEMORY.md).
enum { k_max_settings = 32, k_max_file = 16384 };

struct s_setting {
    const char *name;
    const char *value;
};

// System Link over UDP is what this build is for, so it is on unless the file says HALO3_LAN=0.
const s_setting k_defaults[] = {
    {"HALO3_LAN", "1"},
    {"HALO3_GUIDE", "interactive"},   // the port menu (Back) is operated with the controllers
};

char g_text[k_max_file + 1];
s_setting g_settings[k_max_settings];
int g_setting_count;
LONG g_state;   // 0: not read, 1: being read, 2: ready

void add(char *name, unsigned name_length, char *value, unsigned value_length)
{
    if (g_setting_count >= k_max_settings || name_length == 0)
        return;
    name[name_length] = 0;     // the '=' or a blank before it
    value[value_length] = 0;   // the line end or a blank after the value (g_text has room past the last byte read)
    s_setting *s = &g_settings[g_setting_count++];
    s->name = name;
    s->value = value;
}

void parse(char *text, unsigned size)
{
    unsigned at = 0;
    while (at < size) {
        unsigned end = at;
        while (end < size && text[end] != '\n' && text[end] != '\r')
            end++;
        unsigned start = at;
        while (start < end && (text[start] == ' ' || text[start] == '\t'))
            start++;
        if (start < end && text[start] != '#' && text[start] != ';') {
            unsigned equals = start;
            while (equals < end && text[equals] != '=')
                equals++;
            if (equals < end) {
                unsigned name_end = equals;
                while (name_end > start && (text[name_end - 1] == ' ' || text[name_end - 1] == '\t'))
                    name_end--;
                unsigned value_start = equals + 1;
                while (value_start < end && (text[value_start] == ' ' || text[value_start] == '\t'))
                    value_start++;
                unsigned value_end = end;
                while (value_end > value_start && (text[value_end - 1] == ' ' || text[value_end - 1] == '\t'))
                    value_end--;
                add(text + start, name_end - start, text + value_start, value_end - value_start);
            }
        }
        at = end + 1;
    }
}

void read_file(void)
{
    HANDLE file = CreateFileA("game:\\halo3_x360.ini", GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
    if (file == INVALID_HANDLE_VALUE)
        return;
    DWORD size = 0;
    if (ReadFile(file, g_text, k_max_file, &size, 0))
        parse(g_text, size);
    CloseHandle(file);
}

} // namespace

extern "C" const char *x360_config(const char *name)
{
    // read once; a second thread arriving meanwhile waits for the first
    if (InterlockedCompareExchange(&g_state, 1, 0) == 0) {
        read_file();
        InterlockedExchange(&g_state, 2);
    } else {
        while (g_state != 2)
            Sleep(1);
    }
    for (int i = 0; i < g_setting_count; i++)
        if (strcmp(g_settings[i].name, name) == 0)
            return g_settings[i].value;
    for (int i = 0; i < (int)(sizeof(k_defaults) / sizeof(k_defaults[0])); i++)
        if (strcmp(k_defaults[i].name, name) == 0)
            return k_defaults[i].value;
    return 0;
}
