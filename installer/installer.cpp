// Halo 3 Open Source: the installer.
//
// A modded console's owner runs this XEX. It finds the owner's own retail Halo 3 (the disc in the drive, or a copy
// extracted to a folder on the hard drive or a USB drive), checks that it is the release this build was made from, and
// installs the open-source build next to it: the game's data files copied from the owner's copy, the resource
// sections the game needs read out of the owner's default.xex, and the open-source executable this installer carries.
// Nothing of the retail game is in this file.
//
// Screen: the CPU composes a 640x360 picture in a linear texture and the GPU stretches it over the screen.
#include <xtl.h>
#include <stdio.h>
#include <string.h>

#include "aes.h"
#include "xex_resources.h"
#include "god.h"
#include "font.h"
#include "vs.h"
#include "ps.h"

// ---- the retail release this build was made from -----------------------------------------------------------------
static const DWORD k_title_id = 0x4D5307E6;
static const DWORD k_title_version = 0x0000002A;
static const DWORD k_retail_xex_size = 8929280;
static const DWORD k_media_id = 0x699E0227;
static const unsigned char k_retail_key[16] = {0x20, 0xB1, 0x85, 0xA5, 0x9D, 0x28, 0xFD, 0xC3,
                                               0x40, 0x58, 0x3F, 0xBB, 0x08, 0x96, 0xBF, 0x91};
// The resource sections the game asks for (tools/retail_resources.py): name, address in the image, size.
static const struct { const char *name; DWORD address, size; } k_resources[] = {
    {"4D5307E6", 0x831DF900, 0x87810}, {"radio_qn", 0x83270000, 0x491}, {"mix_l360", 0x83270500, 0x210},
    {"occl_qn", 0x83270780, 0x449},    {"obstr_qn", 0x83270C00, 0x437}, {"01", 0x83280000, 0xA000},
    {"00", 0x83290000, 0x138},
};
static const DWORD k_image_base = 0x82000000;
// Where it can install: the drive, its name for the user and its device (for launching).
static const struct { const char *label, *root, *device; } k_targets[] = {
    {"the hard drive", "hdd:", "\\Device\\Harddisk0\\Partition1"},
    {"USB drive 1", "usb0:", "\\Device\\Mass0"},
    {"USB drive 2", "usb1:", "\\Device\\Mass1"},
};
static const int k_target_count = sizeof(k_targets) / sizeof(k_targets[0]);
static const char *k_install_folder = "Games\\Halo 3 Open Source";
static char k_install_dir[MAX_PATH] = "hdd:\\Games\\Halo 3 Open Source";   // set from the chosen target
static char g_install_launch[MAX_PATH];
static const char *k_default_ini =
    "# Halo 3 Open Source settings: one NAME=value per line.\r\n"
    "# Sound is on. To turn it off: HALO3_NO_SOUND=1\r\n"
    "# Online play on SlopBox Live (https://slopboxlive.com): sign in from the port menu (Back). To turn it off, put a #\r\n"
    "# at the start of the next line.\r\n"
    "HALO3_LIVE_SERVER=https://slopboxlive.com\r\n";

// ---- drives ----------------------------------------------------------------------------------------------------
struct s_ansi_string { USHORT length, maximum_length; const char *buffer; };
extern "C" LONG __stdcall ObCreateSymbolicLink(s_ansi_string *link, s_ansi_string *device);
static void mount(const char *link, const char *device)
{
    s_ansi_string l = {(USHORT)strlen(link), (USHORT)(strlen(link) + 1), link};
    s_ansi_string d = {(USHORT)strlen(device), (USHORT)(strlen(device) + 1), device};
    ObCreateSymbolicLink(&l, &d);
}

// ---- shared state between the screen and the worker ----------------------------------------------------------------
enum e_state { _scanning, _no_source, _choose, _confirm, _installing, _done, _failed, _cancelled };
struct s_source {
    char path[MAX_PATH];     // the copy: a folder, or for Games on Demand the 4D5307E6 folder
    char header[MAX_PATH];   // Games on Demand: the package's header file ("" for a folder or the disc)
    char label[110];
    int maps;
    bool expansion;          // a source of the expansion maps (Halo 3: ODST Disc 2), not of the game
};

// ---- the multiplayer expansion maps --------------------------------------------------------------------------------
// The Heroic, Legendary, Cold Storage, Mythic and Mythic II map packs, all 13 on Halo 3: ODST's second disc ("Halo 3
// Mythic", a Halo 3 build) as loose files: maps\<map>.map, maps\info\<map>.mapinfo, maps\images\<image>*.blf. They
// are imported flat into <install>\dlc\h3dlc\, which the game lists and mounts as a map pack (src/x360_dlc.cpp).
static const struct { const char *map, *image, *title; } k_expansion_maps[] = {
    {"armory", "dlc_armory", "Rat's Nest"},       {"bunkerworld", "dlc_bunkerworld", "Standoff"},
    {"warehouse", "dlc_warehouse", "Foundry"},    {"ghosttown", "dlc_ghost_town", "Ghost Town"},
    {"lockout", "dlc_lockout", "Blackout"},       {"sidewinder", "dlc_sidewinder", "Avalanche"},
    {"chillout", "dlc_chillout", "Cold Storage"}, {"descent", "dlc_descent", "Assembly"},
    {"sandbox", "dlc_sandbox", "Sandbox"},        {"spacecamp", "dlc_space_camp", "Orbital"},
    {"docks", "dlc_docks", "Longshore"},          {"fortress", "dlc_citadel", "Citadel"},
    {"midship", "dlc_midship", "Heretic"},
};
static const int k_expansion_count = sizeof(k_expansion_maps) / sizeof(k_expansion_maps[0]);
static const char *const k_image_suffixes[] = {".blf", "_sm.blf", "_variant.blf", "_clip.blf", "_film.blf"};
static const char *k_expansion_pack = "h3dlc";
static volatile e_state g_state = _scanning;
static s_source g_sources[16];
static int g_source_count;
static int g_selected;
static char g_status[128] = "Looking for Halo 3...";
static char g_error[192];
static volatile ULONGLONG g_done_bytes, g_total_bytes;
static int g_target;                          // index in k_targets
static bool g_target_available[3] = {true};   // the hard drive; USB drives when present
static bool g_multiplayer_only;               // leave the campaign levels out
static int g_confirm_row;                     // the confirm screen's selected setting
static volatile bool g_cancel;                // B while installing

static void set_status(const char *text) { strncpy_s(g_status, sizeof(g_status), text, _TRUNCATE); }
static void fail(const char *text)
{
    strncpy_s(g_error, sizeof(g_error), text, _TRUNCATE);
    g_state = _failed;
}

static bool file_exists(const char *path) { return GetFileAttributesA(path) != (DWORD)-1; }

static DWORD be32(const unsigned char *p) { return (DWORD)p[0] << 24 | (DWORD)p[1] << 16 | (DWORD)p[2] << 8 | p[3]; }

// The XEX's optional header with this key, or 0 (headers are inside the first `length` bytes).
static DWORD xex_header(const unsigned char *x, DWORD length, DWORD key)
{
    DWORD count = be32(x + 0x14);
    for (DWORD i = 0; i < count && 0x20 + 8 * i <= length; ++i)
        if (be32(x + 0x18 + 8 * i) == key)
            return be32(x + 0x1C + 8 * i);
    return 0;
}

// Reads the XEX's headers (everything before the image) into `buffer`; returns their size, 0 on failure.
static DWORD read_xex_headers(const char *path, unsigned char *buffer, DWORD capacity, DWORD *file_size)
{
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
    if (f == INVALID_HANDLE_VALUE)
        return 0;
    *file_size = GetFileSize(f, 0);
    DWORD read = 0;
    bool ok = ReadFile(f, buffer, 0x18, &read, 0) && read == 0x18 && memcmp(buffer, "XEX2", 4) == 0;
    DWORD header_size = ok ? be32(buffer + 8) : 0;
    if (ok && header_size <= capacity) {
        SetFilePointer(f, 0, 0, FILE_BEGIN);
        ok = ReadFile(f, buffer, header_size, &read, 0) && read == header_size;
    } else {
        ok = false;
    }
    CloseHandle(f);
    return ok ? header_size : 0;
}

static bool is_retail_halo3(const char *xex_path)
{
    static unsigned char headers[0x10000];
    DWORD size = 0, length = read_xex_headers(xex_path, headers, sizeof(headers), &size);
    if (!length || size != k_retail_xex_size)
        return false;
    DWORD info = xex_header(headers, length, 0x40006);
    return info && info + 16 <= length && be32(headers + info + 12) == k_title_id &&
           be32(headers + info + 4) == k_title_version;
}

static int count_maps(const char *dir)
{
    char pattern[MAX_PATH];
    sprintf_s(pattern, sizeof(pattern), "%s\\maps\\*.map", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    int n = 0;
    if (h != INVALID_HANDLE_VALUE) {
        do
            ++n;
        while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    return n;
}

// ---- Games on Demand -------------------------------------------------------------------------------------------
static s_god g_god;

struct s_god_find { const char *want; unsigned sector, size; bool found; };
static bool god_find_entry(void *user, const char *name, unsigned sector, unsigned size, bool)
{
    s_god_find *f = (s_god_find *)user;
    if (_stricmp(name, f->want) != 0)
        return true;
    f->sector = sector;
    f->size = size;
    f->found = true;
    return false;
}

static bool god_count_map(void *user, const char *name, unsigned, unsigned, bool is_dir)
{
    size_t n = strlen(name);
    if (!is_dir && n > 4 && _stricmp(name + n - 4, ".map") == 0)
        ++*(int *)user;
    return true;
}

static bool is_expansion_map_file(const char *name)
{
    for (int i = 0; i < k_expansion_count; ++i) {
        char file[64];
        sprintf_s(file, sizeof(file), "%s.map", k_expansion_maps[i].map);
        if (_stricmp(name, file) == 0)
            return true;
    }
    return false;
}

static bool god_count_expansion_map(void *user, const char *name, unsigned, unsigned, bool is_dir)
{
    if (!is_dir && is_expansion_map_file(name))
        ++*(int *)user;
    return true;
}

// The entry `name` in the package directory at (sector, size), or false.
static bool god_lookup(unsigned sector, unsigned size, const char *name, unsigned *found_sector, unsigned *found_size)
{
    s_god_find f = {name, 0, 0, false};
    god_walk(&g_god, sector, size, god_find_entry, &f);
    *found_sector = f.sector;
    *found_size = f.size;
    return f.found;
}

// How many of the expansion maps a folder holds (its .map and .mapinfo both there).
static int count_expansion_maps(const char *dir)
{
    int n = 0;
    for (int i = 0; i < k_expansion_count; ++i) {
        char map[MAX_PATH], info[MAX_PATH];
        sprintf_s(map, sizeof(map), "%s\\maps\\%s.map", dir, k_expansion_maps[i].map);
        sprintf_s(info, sizeof(info), "%s\\maps\\info\\%s.mapinfo", dir, k_expansion_maps[i].map);
        if (file_exists(map) && file_exists(info))
            ++n;
    }
    return n;
}

static void add_expansion_source(const char *path, const char *header, const char *where, int maps)
{
    if (g_source_count >= 16 || maps == 0)
        return;
    s_source &s = g_sources[g_source_count++];
    strcpy_s(s.path, sizeof(s.path), path);
    strcpy_s(s.header, sizeof(s.header), header);
    s.maps = maps;
    s.expansion = true;
    sprintf_s(s.label, sizeof(s.label), "Expansion maps: %s%s  (%s, %d of %d)", header[0] ? "Games on Demand " : "",
              path, where, maps, k_expansion_count);
}

// The package header's identity (title, version, media id at 0x354..0x363) is the retail release's.
static bool god_header_is_retail_halo3(const char *header)
{
    FILE *f = fopen(header, "rb");
    if (!f)
        return false;
    unsigned char h[0x364];
    bool ok = fread(h, 1, sizeof(h), f) == sizeof(h);
    fclose(f);
    return ok && be32(h + 0x354) == k_media_id && be32(h + 0x358) == k_title_version && be32(h + 0x360) == k_title_id;
}

static void consider_god(const char *title_dir, const char *where)
{
    char pattern[MAX_PATH];
    sprintf_s(pattern, sizeof(pattern), "%s\\00007000\\*", title_dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do {
        if (g_source_count >= 16 || (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            continue;
        char header[MAX_PATH];
        sprintf_s(header, sizeof(header), "%s\\00007000\\%s", title_dir, fd.cFileName);
        // the retail game, or another Halo 3 package (ODST's second disc) holding the expansion maps
        bool retail = god_header_is_retail_halo3(header);
        if (!god_open(&g_god, header))
            continue;
        s_god_find maps = {"maps", 0, 0, false};
        god_walk(&g_god, g_god.root_sector, g_god.root_size, god_find_entry, &maps);
        int count = 0, expansion = 0;
        if (maps.found) {
            god_walk(&g_god, maps.sector, maps.size, god_count_map, &count);
            god_walk(&g_god, maps.sector, maps.size, god_count_expansion_map, &expansion);
        }
        god_close(&g_god);
        if (expansion)
            add_expansion_source(title_dir, header, where, expansion);
        if (!maps.found || !retail || g_source_count >= 16)
            continue;
        s_source &s = g_sources[g_source_count++];
        strcpy_s(s.path, sizeof(s.path), title_dir);
        strcpy_s(s.header, sizeof(s.header), header);
        s.maps = count;
        sprintf_s(s.label, sizeof(s.label), "Games on Demand: %s  (%s, %d maps)", title_dir, where, count);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

static void consider(const char *dir, const char *where)
{
    size_t dir_length = strlen(dir), folder_length = strlen(k_install_folder);
    if (g_source_count >= 16 ||
        (dir_length >= folder_length && _stricmp(dir + dir_length - folder_length, k_install_folder) == 0))
        return;
    size_t length = strlen(dir);
    if (length >= 8 && _stricmp(dir + length - 8, "4D5307E6") == 0) {
        consider_god(dir, where);
        return;
    }
    add_expansion_source(dir, "", where, count_expansion_maps(dir));
    char xex[MAX_PATH], shared[MAX_PATH];
    sprintf_s(xex, sizeof(xex), "%s\\default.xex", dir);
    sprintf_s(shared, sizeof(shared), "%s\\maps\\shared.map", dir);
    if (g_source_count >= 16 || !file_exists(xex) || !file_exists(shared) || !is_retail_halo3(xex))
        return;
    s_source &s = g_sources[g_source_count++];
    strcpy_s(s.path, sizeof(s.path), dir);
    s.maps = count_maps(dir);
    sprintf_s(s.label, sizeof(s.label), "%s  (%s, %d maps)", dir, where, s.maps);
}

static void scan_tree(const char *dir, const char *where, int depth)
{
    consider(dir, where);
    if (depth == 0)
        return;
    char pattern[MAX_PATH];
    sprintf_s(pattern, sizeof(pattern), "%s\\*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == '.' || fd.cFileName[0] == '$')
            continue;
        if (_stricmp(fd.cFileName, "Content") == 0 || _stricmp(fd.cFileName, "Cache") == 0)
            continue;
        char child[MAX_PATH];
        sprintf_s(child, sizeof(child), "%s\\%s", dir, fd.cFileName);
        scan_tree(child, where, depth - 1);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

static DWORD WINAPI scan(LPVOID)
{
    set_status("Looking for Halo 3 on the disc, the hard drive and USB drives...");
    consider("dvd:", "disc");
    scan_tree("hdd:", "hard drive", 3);
    consider_god("hdd:\\Content\\0000000000000000\\4D5307E6", "hard drive");
    consider_god("usb0:\\Content\\0000000000000000\\4D5307E6", "USB");
    consider_god("usb1:\\Content\\0000000000000000\\4D5307E6", "USB");
    scan_tree("usb0:", "USB", 3);
    scan_tree("usb1:", "USB", 3);
    for (int i = 1; i < k_target_count; ++i) {
        char root[16];
        sprintf_s(root, sizeof(root), "%s\\", k_targets[i].root);
        ULARGE_INTEGER free_bytes;
        g_target_available[i] = GetDiskFreeSpaceExA(root, &free_bytes, 0, 0) != 0;
    }
    g_state = g_source_count ? _choose : _no_source;
    return 0;
}

// ---- install ---------------------------------------------------------------------------------------------------
static unsigned char g_copy_buffer[8 << 20];   // large pieces: the source and the copy share the hard drive

// maps\005_intro.map .. maps\130_epilogue.map: the campaign levels (mainmenu, shared and campaign.map stay).
static bool is_campaign_level(const char *name)
{
    size_t n = strlen(name);
    return n > 8 && name[0] >= '0' && name[0] <= '9' && name[1] >= '0' && name[1] <= '9' && name[2] >= '0' &&
           name[2] <= '9' && name[3] == '_' && _stricmp(name + n - 4, ".map") == 0;
}

static bool skip_entry(const char *name, int depth)
{
    if (g_multiplayer_only && depth == 1 && is_campaign_level(name))
        return true;
    return name[0] == '.' || name[0] == '$' || (depth == 0 && _stricmp(name, "default.xex") == 0) ||
           (depth == 0 && _stricmp(name, "x360") == 0) || (depth == 0 && _stricmp(name, "halo3_x360.ini") == 0) ||
           _stricmp(name, "nxeart") == 0;
}

static ULONGLONG tree_size(const char *dir, int depth)
{
    ULONGLONG total = 0;
    char pattern[MAX_PATH];
    sprintf_s(pattern, sizeof(pattern), "%s\\*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    do {
        if (skip_entry(fd.cFileName, depth))
            continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            char child[MAX_PATH];
            sprintf_s(child, sizeof(child), "%s\\%s", dir, fd.cFileName);
            total += tree_size(child, depth + 1);
        } else {
            total += ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return total;
}

static bool write_file(const char *path, const void *data, DWORD size)
{
    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    DWORD written = 0;
    bool ok = WriteFile(f, data, size, &written, 0) && written == size;
    CloseHandle(f);
    return ok;
}

static bool copy_file(const char *from, const char *to, ULONGLONG size)
{
    // Already there at the same size: an earlier, interrupted install copied it.
    WIN32_FILE_ATTRIBUTE_DATA existing;
    if (GetFileAttributesExA(to, GetFileExInfoStandard, &existing) &&
        (((ULONGLONG)existing.nFileSizeHigh << 32) | existing.nFileSizeLow) == size) {
        g_done_bytes += size;
        return true;
    }
    HANDLE in = CreateFileA(from, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, 0);
    if (in == INVALID_HANDLE_VALUE)
        return false;
    HANDLE out = CreateFileA(to, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (out == INVALID_HANDLE_VALUE) {
        CloseHandle(in);
        return false;
    }
    bool ok = true;
    for (;;) {
        DWORD read = 0, written = 0;
        if (!ReadFile(in, g_copy_buffer, sizeof(g_copy_buffer), &read, 0)) {
            ok = false;
            break;
        }
        if (read == 0)
            break;
        if (!WriteFile(out, g_copy_buffer, read, &written, 0) || written != read) {
            ok = false;
            break;
        }
        g_done_bytes += read;
        if (g_cancel) {
            ok = false;
            break;
        }
    }
    CloseHandle(in);
    CloseHandle(out);
    if (!ok)
        DeleteFileA(to);   // a partial file would look complete to a later run only if its size matched; remove it
    return ok;
}

static bool copy_tree(const char *from, const char *to, int depth)
{
    CreateDirectoryA(to, 0);
    char pattern[MAX_PATH];
    sprintf_s(pattern, sizeof(pattern), "%s\\*", from);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return true;
    bool ok = true;
    do {
        if (skip_entry(fd.cFileName, depth))
            continue;
        char a[MAX_PATH], b[MAX_PATH];
        sprintf_s(a, sizeof(a), "%s\\%s", from, fd.cFileName);
        sprintf_s(b, sizeof(b), "%s\\%s", to, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            ok = copy_tree(a, b, depth + 1);
        } else {
            char text[128];
            sprintf_s(text, sizeof(text), "Copying %s", fd.cFileName);
            set_status(text);
            ok = copy_file(a, b, ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow);
            if (!ok && !g_cancel)
                sprintf_s(g_error, sizeof(g_error), "Could not copy %s", a);
        }
    } while (ok && FindNextFileA(h, &fd));
    FindClose(h);
    return ok;
}

// The owner's default.xex: the resource sections read out of it (xex_resources.h), written to
// <install>/x360/res/<name>.bin for src/x360_resources.cpp.
static bool extract_resources(const char *xex_path)
{
    const int n = sizeof(k_resources) / sizeof(k_resources[0]);
    s_xex_range ranges[n];
    unsigned char *outputs[n];
    bool ok = true;
    for (int i = 0; i < n; ++i) {
        ranges[i].name = k_resources[i].name;
        ranges[i].address = k_resources[i].address;
        ranges[i].size = k_resources[i].size;
        outputs[i] = (unsigned char *)XPhysicalAlloc(k_resources[i].size, MAXULONG_PTR, 0, PAGE_READWRITE);
        if (outputs[i])
            memset(outputs[i], 0, k_resources[i].size);
        else
            ok = false;
    }
    ok = ok && xex_read_ranges(xex_path, ranges, n, outputs, g_copy_buffer, sizeof(g_copy_buffer), k_retail_key, k_image_base);

    char dir[MAX_PATH], path[MAX_PATH];
    sprintf_s(dir, sizeof(dir), "%s\\x360", k_install_dir);
    CreateDirectoryA(dir, 0);
    sprintf_s(dir, sizeof(dir), "%s\\x360\\res", k_install_dir);
    CreateDirectoryA(dir, 0);
    for (int i = 0; i < n; ++i) {
        sprintf_s(path, sizeof(path), "%s\\%s.bin", dir, k_resources[i].name);
        if (ok && !write_file(path, outputs[i], k_resources[i].size))
            ok = false;
        if (outputs[i])
            XPhysicalFree(outputs[i]);
    }
    return ok;
}

// Room for what is not there yet (an interrupted install's files are skipped), and 64 MB to spare.
static bool check_space(ULONGLONG total)
{
    ULONGLONG present = tree_size(k_install_dir, 0);
    ULONGLONG needed = total > present ? total - present : 0;
    ULARGE_INTEGER free_bytes;
    char root[16];
    sprintf_s(root, sizeof(root), "%s\\", k_targets[g_target].root);
    if (GetDiskFreeSpaceExA(root, &free_bytes, 0, 0) && free_bytes.QuadPart < needed + (64ull << 20)) {
        sprintf_s(g_error, sizeof(g_error), "Not enough space on %s: %u MB needed, %u MB free", k_targets[g_target].label,
                  (unsigned)((needed >> 20) + 64), (unsigned)(free_bytes.QuadPart >> 20));
        return false;
    }
    return true;
}

// Room for `total` more bytes on the chosen drive, and 64 MB to spare.
static bool check_free(ULONGLONG total)
{
    ULARGE_INTEGER free_bytes;
    char root[16];
    sprintf_s(root, sizeof(root), "%s\\", k_targets[g_target].root);
    if (GetDiskFreeSpaceExA(root, &free_bytes, 0, 0) && free_bytes.QuadPart < total + (64ull << 20)) {
        sprintf_s(g_error, sizeof(g_error), "Not enough space on %s: %u MB needed, %u MB free", k_targets[g_target].label,
                  (unsigned)((total >> 20) + 64), (unsigned)(free_bytes.QuadPart >> 20));
        return false;
    }
    return true;
}

struct s_god_job { const char *to; int depth; bool measure; bool ok; };
static bool god_progress(void *, unsigned bytes)
{
    g_done_bytes += bytes;
    return !g_cancel;
}

// Measures (job->measure) or copies the package's files under one directory, as copy_tree does for a folder.
static bool god_install_visit(void *user, const char *name, unsigned sector, unsigned size, bool is_dir)
{
    s_god_job *job = (s_god_job *)user;
    if (skip_entry(name, job->depth))
        return true;
    char to[MAX_PATH];
    sprintf_s(to, sizeof(to), "%s\\%s", job->to, name);
    if (is_dir) {
        if (!job->measure)
            CreateDirectoryA(to, 0);
        s_god_job child = {to, job->depth + 1, job->measure, true};
        if (!god_walk(&g_god, sector, size, god_install_visit, &child) || !child.ok) {
            job->ok = false;
            return false;
        }
        return true;
    }
    if (job->measure) {
        g_total_bytes += size;
        return true;
    }
    WIN32_FILE_ATTRIBUTE_DATA existing;
    if (GetFileAttributesExA(to, GetFileExInfoStandard, &existing) && existing.nFileSizeHigh == 0 &&
        existing.nFileSizeLow == size) {
        g_done_bytes += size;   // copied by an earlier, interrupted install
        return true;
    }
    char text[128];
    sprintf_s(text, sizeof(text), "Copying %s", name);
    set_status(text);
    FILE *out = fopen(to, "wb");
    bool ok = out && god_copy_file(&g_god, sector, size, out, g_copy_buffer, sizeof(g_copy_buffer), god_progress, 0);
    if (out)
        fclose(out);
    if (!ok) {
        DeleteFileA(to);
        if (!g_cancel)
            sprintf_s(g_error, sizeof(g_error), "Could not copy %s out of the Games on Demand package", name);
        job->ok = false;
        return false;
    }
    return true;
}

// Copies the package's files; writes its default.xex to `retail_xex` for the resource extraction.
static bool install_from_god(const s_source &source, const char *retail_xex)
{
    if (!god_open(&g_god, source.header)) {
        fail("Could not open the Games on Demand package");
        return false;
    }
    set_status("Measuring...");
    g_total_bytes = 0;
    s_god_job measure = {k_install_dir, 0, true, true};
    god_walk(&g_god, g_god.root_sector, g_god.root_size, god_install_visit, &measure);
    if (!check_space(g_total_bytes)) {
        god_close(&g_god);
        g_state = _failed;
        return false;
    }
    s_god_job copy = {k_install_dir, 0, false, true};
    if (!god_walk(&g_god, g_god.root_sector, g_god.root_size, god_install_visit, &copy) || !copy.ok) {
        god_close(&g_god);
        if (!g_error[0])
            strcpy_s(g_error, sizeof(g_error), "Copying the game's files failed");
        g_state = _failed;
        return false;
    }
    s_god_find xex = {"default.xex", 0, 0, false};
    god_walk(&g_god, g_god.root_sector, g_god.root_size, god_find_entry, &xex);
    FILE *out = xex.found ? fopen(retail_xex, "wb") : 0;
    bool ok = out && god_copy_file(&g_god, xex.sector, xex.size, out, g_copy_buffer, sizeof(g_copy_buffer), 0, 0);
    if (out)
        fclose(out);
    god_close(&g_god);
    if (!ok || !is_retail_halo3(retail_xex)) {
        DeleteFileA(retail_xex);
        fail("The package's default.xex is not the expected Halo 3 release");
        return false;
    }
    return true;
}

// One expansion file to import: where it is in the source, where it goes, its size.
struct s_expansion_file {
    char from[MAX_PATH];   // a folder source: its path
    unsigned sector;       // a Games on Demand source: where it is in the package
    ULONGLONG size;
    char to[MAX_PATH];
    bool required;         // the .map and .mapinfo; the preview images are imported when there
};
static s_expansion_file g_expansion_files[13 * 7];
static int g_expansion_file_count;

static void add_expansion_file(const char *from, unsigned sector, ULONGLONG size, const char *name, bool required)
{
    s_expansion_file &f = g_expansion_files[g_expansion_file_count++];
    strcpy_s(f.from, sizeof(f.from), from);
    f.sector = sector;
    f.size = size;
    f.required = required;
    sprintf_s(f.to, sizeof(f.to), "%s\\dlc\\%s\\%s", k_install_dir, k_expansion_pack, name);
}

// The files of each expansion map the source holds, from a folder (or the disc).
static void list_expansion_files_in_folder(const char *dir)
{
    for (int i = 0; i < k_expansion_count; ++i) {
        char names[7][64], paths[7][MAX_PATH];
        sprintf_s(names[0], sizeof(names[0]), "%s.map", k_expansion_maps[i].map);
        sprintf_s(paths[0], sizeof(paths[0]), "%s\\maps\\%s", dir, names[0]);
        sprintf_s(names[1], sizeof(names[1]), "%s.mapinfo", k_expansion_maps[i].map);
        sprintf_s(paths[1], sizeof(paths[1]), "%s\\maps\\info\\%s", dir, names[1]);
        for (int k = 0; k < 5; ++k) {
            sprintf_s(names[2 + k], sizeof(names[2 + k]), "%s%s", k_expansion_maps[i].image, k_image_suffixes[k]);
            sprintf_s(paths[2 + k], sizeof(paths[2 + k]), "%s\\maps\\images\\%s", dir, names[2 + k]);
        }
        WIN32_FILE_ATTRIBUTE_DATA a[2];
        if (!GetFileAttributesExA(paths[0], GetFileExInfoStandard, &a[0]) ||
            !GetFileAttributesExA(paths[1], GetFileExInfoStandard, &a[1]))
            continue;
        for (int k = 0; k < 7; ++k) {
            WIN32_FILE_ATTRIBUTE_DATA d;
            if (GetFileAttributesExA(paths[k], GetFileExInfoStandard, &d))
                add_expansion_file(paths[k], 0, ((ULONGLONG)d.nFileSizeHigh << 32) | d.nFileSizeLow, names[k], k < 2);
        }
    }
}

// The same from a Games on Demand package (opened in g_god).
static void list_expansion_files_in_god()
{
    unsigned maps_sector, maps_size, info_sector = 0, info_size = 0, images_sector = 0, images_size = 0;
    if (!god_lookup(g_god.root_sector, g_god.root_size, "maps", &maps_sector, &maps_size))
        return;
    bool has_info = god_lookup(maps_sector, maps_size, "info", &info_sector, &info_size);
    bool has_images = god_lookup(maps_sector, maps_size, "images", &images_sector, &images_size);
    for (int i = 0; i < k_expansion_count; ++i) {
        char map[64], info[64];
        sprintf_s(map, sizeof(map), "%s.map", k_expansion_maps[i].map);
        sprintf_s(info, sizeof(info), "%s.mapinfo", k_expansion_maps[i].map);
        unsigned ms, mz, is, iz;
        if (!has_info || !god_lookup(maps_sector, maps_size, map, &ms, &mz) ||
            !god_lookup(info_sector, info_size, info, &is, &iz))
            continue;
        add_expansion_file("", ms, mz, map, true);
        add_expansion_file("", is, iz, info, true);
        for (int k = 0; has_images && k < 5; ++k) {
            char image[64];
            unsigned s, z;
            sprintf_s(image, sizeof(image), "%s%s", k_expansion_maps[i].image, k_image_suffixes[k]);
            if (god_lookup(images_sector, images_size, image, &s, &z))
                add_expansion_file("", s, z, image, false);
        }
    }
}

// Imports the expansion maps into an installed game on the chosen drive.
static DWORD WINAPI import_expansion(LPVOID)
{
    const s_source &source = g_sources[g_selected];
    char path[MAX_PATH];
    g_error[0] = 0;
    g_done_bytes = g_total_bytes = 0;
    sprintf_s(path, sizeof(path), "%s\\default.xex", k_install_dir);
    if (!file_exists(path)) {
        sprintf_s(g_error, sizeof(g_error), "Halo 3 Open Source is not installed on %s: install the game first",
                  k_targets[g_target].label);
        g_state = _failed;
        return 0;
    }
    set_status("Measuring...");
    g_expansion_file_count = 0;
    bool god = source.header[0] != 0;
    if (god) {
        if (!god_open(&g_god, source.header)) {
            fail("Could not open the Games on Demand package");
            return 0;
        }
        list_expansion_files_in_god();
    } else {
        list_expansion_files_in_folder(source.path);
    }
    for (int i = 0; i < g_expansion_file_count; ++i)
        g_total_bytes += g_expansion_files[i].size;
    if (g_expansion_file_count == 0 || !check_free(g_total_bytes)) {
        if (god)
            god_close(&g_god);
        if (!g_error[0])
            strcpy_s(g_error, sizeof(g_error), "No expansion maps found in this copy");
        g_state = _failed;
        return 0;
    }
    sprintf_s(path, sizeof(path), "%s\\dlc", k_install_dir);
    CreateDirectoryA(path, 0);
    sprintf_s(path, sizeof(path), "%s\\dlc\\%s", k_install_dir, k_expansion_pack);
    CreateDirectoryA(path, 0);
    bool ok = true;
    for (int i = 0; ok && i < g_expansion_file_count; ++i) {
        const s_expansion_file &f = g_expansion_files[i];
        const char *name = strrchr(f.to, '\\') + 1;
        char text[128];
        sprintf_s(text, sizeof(text), "Importing %s", name);
        set_status(text);
        if (!god) {
            ok = copy_file(f.from, f.to, f.size);
        } else {
            WIN32_FILE_ATTRIBUTE_DATA existing;
            if (GetFileAttributesExA(f.to, GetFileExInfoStandard, &existing) && existing.nFileSizeHigh == 0 &&
                existing.nFileSizeLow == f.size) {
                g_done_bytes += f.size;   // imported by an earlier, interrupted run
                continue;
            }
            FILE *out = fopen(f.to, "wb");
            ok = out && god_copy_file(&g_god, f.sector, (unsigned)f.size, out, g_copy_buffer, sizeof(g_copy_buffer),
                                      god_progress, 0);
            if (out)
                fclose(out);
            if (!ok)
                DeleteFileA(f.to);
        }
        if (!ok && !g_cancel)
            sprintf_s(g_error, sizeof(g_error), "Could not import %s", name);
    }
    if (god)
        god_close(&g_god);
    if (!ok) {
        g_state = g_cancel ? _cancelled : _failed;
        return 0;
    }
    set_status("Imported.");
    g_state = _done;
    return 0;
}

static DWORD WINAPI install(LPVOID)
{
    const s_source &source = g_sources[g_selected];
    char path[MAX_PATH];
    char games[MAX_PATH];
    sprintf_s(games, sizeof(games), "%s\\Games", k_targets[g_target].root);
    CreateDirectoryA(games, 0);
    CreateDirectoryA(k_install_dir, 0);
    g_error[0] = 0;

    g_done_bytes = 0;
    char retail_xex[MAX_PATH];
    if (source.header[0]) {
        sprintf_s(retail_xex, sizeof(retail_xex), "%s\\x360", k_install_dir);
        CreateDirectoryA(retail_xex, 0);
        sprintf_s(retail_xex, sizeof(retail_xex), "%s\\x360\\retail_default.xex", k_install_dir);
        if (!install_from_god(source, retail_xex)) {
            if (g_cancel)
                g_state = _cancelled;
            return 0;
        }
    } else {
        set_status("Measuring...");
        g_total_bytes = tree_size(source.path, 0);
        if (!check_space(g_total_bytes)) {
            g_state = _failed;
            return 0;
        }
        if (!copy_tree(source.path, k_install_dir, 0)) {
            if (g_cancel) {
                g_state = _cancelled;
                return 0;
            }
            if (!g_error[0])
                strcpy_s(g_error, sizeof(g_error), "Copying the game's files failed (is the hard drive full?)");
            g_state = _failed;
            return 0;
        }
        sprintf_s(retail_xex, sizeof(retail_xex), "%s\\default.xex", source.path);
    }

    set_status("Reading the game's resources from your default.xex...");
    bool resources = extract_resources(retail_xex);
    if (source.header[0])
        DeleteFileA(retail_xex);   // the temporary copy out of the package
    if (!resources) {
        fail("Could not read the resources from your default.xex");
        return 0;
    }

    set_status("Writing the open-source executable...");
    void *game = 0;
    ULONG game_size = 0;
    sprintf_s(path, sizeof(path), "%s\\default.xex", k_install_dir);
    if (!XGetModuleSection(GetModuleHandle(0), "h3game", &game, &game_size) || !write_file(path, game, game_size)) {
        fail("Could not write the open-source default.xex");
        return 0;
    }
    sprintf_s(path, sizeof(path), "%s\\halo3_x360.ini", k_install_dir);
    if (!file_exists(path))
        write_file(path, k_default_ini, (DWORD)strlen(k_default_ini));
    set_status("Installed.");
    g_state = _done;
    return 0;
}

// ---- screen ----------------------------------------------------------------------------------------------------
enum { k_width = 640, k_height = 360 };
static DWORD *g_pixels;
static int g_pitch;   // in pixels

static void fill(int x, int y, int w, int h, DWORD color)
{
    for (int j = y; j < y + h && j < k_height; ++j)
        for (int i = x; i < x + w && i < k_width; ++i)
            if (i >= 0 && j >= 0)
                g_pixels[j * g_pitch + i] = color;
}

static int text(int x, int y, const char *s, DWORD color)
{
    for (; *s; ++s) {
        int c = (unsigned char)*s;
        if (c < k_font_first || c > k_font_last)
            c = '?';
        const unsigned char *glyph = k_font_pixels[c - k_font_first];
        for (int j = 0; j < k_font_height; ++j) {
            int py = y + j;
            if (py < 0 || py >= k_height)
                continue;
            for (int i = 0; i < k_font_cell; ++i) {
                int px = x + i, a = glyph[j * k_font_cell + i];
                if (!a || px < 0 || px >= k_width)
                    continue;
                DWORD &d = g_pixels[py * g_pitch + px];
                DWORD r = ((color >> 16 & 255) * a + (d >> 16 & 255) * (255 - a)) / 255;
                DWORD g = ((color >> 8 & 255) * a + (d >> 8 & 255) * (255 - a)) / 255;
                DWORD b = ((color & 255) * a + (d & 255) * (255 - a)) / 255;
                d = 0xFF000000 | r << 16 | g << 8 | b;
            }
        }
        x += k_font_advance[c - k_font_first];
    }
    return x;
}

static void draw()
{
    const DWORD background = 0xFF101820, white = 0xFFFFFFFF, grey = 0xFF9AA4B0, accent = 0xFF4FA3E0;
    fill(0, 0, k_width, k_height, background);
    fill(0, 0, k_width, 44, 0xFF18263A);
    text(24, 11, "Halo 3 Open Source - installer", white);
    int y = 64;
    switch (g_state) {
    case _scanning:
        text(24, y, g_status, grey);
        break;
    case _no_source:
        text(24, y, "No retail Halo 3 found.", white);
        text(24, y + 32, "Put the Halo 3 disc in the drive, or copy the game's files", grey);
        text(24, y + 56, "(default.xex and maps\\) to a folder on the hard drive or a USB drive.", grey);
        text(24, 318, "B  Back to the dashboard", grey);
        break;
    case _choose:
        text(24, y, "Choose your copy of Halo 3:", white);
        for (int i = 0; i < g_source_count; ++i) {
            if (i == g_selected)
                fill(16, y + 30 + 28 * i, k_width - 32, 26, 0xFF24405E);
            text(28, y + 32 + 28 * i, g_sources[i].label, i == g_selected ? white : grey);
        }
        text(24, 318, "A  Install from this copy        B  Back to the dashboard", grey);
        break;
    case _confirm: {
        if (g_sources[g_selected].expansion) {
            char where[96];
            sprintf_s(where, sizeof(where), "<  %s  >", k_targets[g_target].label);
            text(24, y, "Import the multiplayer expansion maps", white);
            text(24, y + 30, "From:", grey);
            text(100, y + 30, g_sources[g_selected].path, white);
            fill(16, y + 64, k_width - 32, 26, 0xFF24405E);
            text(24, y + 66, "Into:", grey);
            text(100, y + 66, where, white);
            char line[96];
            sprintf_s(line, sizeof(line), "%d of the %d expansion maps go into Games\\Halo 3 Open Source\\dlc.",
                      g_sources[g_selected].maps, k_expansion_count);
            text(24, y + 106, line, grey);
            text(24, y + 130, "Install the game on that drive first. Nothing is changed in your copy.", grey);
            text(24, 318, "A  Import      B  Back      Left/Right  Change drive", grey);
            break;
        }
        text(24, y, "Install Halo 3 Open Source", white);
        text(24, y + 30, "From:", grey);
        text(100, y + 30, g_sources[g_selected].path, white);
        const char *what = g_multiplayer_only ? "<  Multiplayer only (about 2.3 GB)  >" : "<  Everything (about 6.1 GB)  >";
        char where[96];
        sprintf_s(where, sizeof(where), "<  %s  >", k_targets[g_target].label);
        if (g_confirm_row == 0)
            fill(16, y + 64, k_width - 32, 26, 0xFF24405E);
        if (g_confirm_row == 1)
            fill(16, y + 94, k_width - 32, 26, 0xFF24405E);
        text(24, y + 66, "Install:", grey);
        text(100, y + 66, what, g_confirm_row == 0 ? white : grey);
        text(24, y + 96, "To:", grey);
        text(100, y + 96, where, g_confirm_row == 1 ? white : grey);
        text(24, y + 136, g_multiplayer_only ? "The campaign levels are left out; run the installer again to add them."
                                             : "The campaign and multiplayer maps are copied from your copy.", grey);
        text(24, y + 160, "Nothing is changed in your copy.", grey);
        text(24, 318, "A  Install      B  Back      Up/Down, Left/Right  Change", grey);
        break;
    }
    case _installing: {
        text(24, y, g_status, white);
        ULONGLONG total = g_total_bytes ? g_total_bytes : 1;
        int filled = (int)((k_width - 48) * (g_done_bytes > total ? total : g_done_bytes) / total);
        fill(24, y + 40, k_width - 48, 18, 0xFF24303E);
        fill(24, y + 40, filled, 18, accent);
        char line[96];
        sprintf_s(line, sizeof(line), "%u of %u MB", (unsigned)(g_done_bytes >> 20), (unsigned)(total >> 20));
        text(24, y + 70, line, grey);
        text(24, 318, g_cancel ? "Stopping..." : "B  Cancel (copied files are kept)", grey);
        break;
    }
    case _done:
        if (g_sources[g_selected].expansion) {
            char line[96];
            sprintf_s(line, sizeof(line), "%d expansion maps are imported into:", g_sources[g_selected].maps);
            text(24, y, line, white);
            char where[MAX_PATH];
            sprintf_s(where, sizeof(where), "%s\\dlc\\%s", k_install_dir, k_expansion_pack);
            text(24, y + 30, where, accent);
            text(24, y + 66, "They are in Custom Games and in the playlists that use them.", grey);
            text(24, 318, "A  Play now        B  Back to the dashboard", grey);
            break;
        }
        text(24, y, "Halo 3 Open Source is installed:", white);
        text(24, y + 30, k_install_dir, accent);
        text(24, y + 66, "Aurora lists it with your games after its next scan.", grey);
        text(24, 318, "A  Play now        B  Back to the dashboard", grey);
        break;
    case _cancelled:
        text(24, y, "The install was cancelled.", white);
        text(24, y + 30, "The files copied so far are kept: run the installer again to continue.", grey);
        text(24, 318, "A  Start over      B  Back to the dashboard", grey);
        break;
    case _failed:
        text(24, y, "The install stopped:", white);
        text(24, y + 30, g_error, accent);
        text(24, y + 66, "Run the installer again to continue; copied files are kept.", grey);
        text(24, 318, "B  Back to the dashboard", grey);
        break;
    }
}

struct s_vertex { float x, y, u, v; };

int main()
{
    mount("\\??\\hdd:", "\\Device\\Harddisk0\\Partition1");
    mount("\\??\\usb0:", "\\Device\\Mass0");
    mount("\\??\\usb1:", "\\Device\\Mass1");
    mount("\\??\\dvd:", "\\Device\\Cdrom0");

    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS pp;
    memset(&pp, 0, sizeof(pp));
    pp.BackBufferWidth = 1280;
    pp.BackBufferHeight = 720;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_ONE;
    IDirect3DDevice9 *device = 0;
    d3d->CreateDevice(0, D3DDEVTYPE_HAL, 0, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &device);
    IDirect3DTexture9 *screen = 0;
    device->CreateTexture(k_width, k_height, 1, 0, D3DFMT_LIN_A8R8G8B8, 0, &screen, 0);
    IDirect3DVertexShader9 *vs = 0;
    IDirect3DPixelShader9 *ps = 0;
    device->CreateVertexShader((const DWORD *)g_vertex_shader, &vs);
    device->CreatePixelShader((const DWORD *)g_pixel_shader, &ps);
    const D3DVERTEXELEMENT9 elements[] = {
        {0, 0, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
        {0, 8, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
        D3DDECL_END()};
    IDirect3DVertexDeclaration9 *declaration = 0;
    device->CreateVertexDeclaration(elements, &declaration);
    const s_vertex quad[4] = {{-1, 1, 0, 0}, {1, 1, 1, 0}, {-1, -1, 0, 1}, {1, -1, 1, 1}};

    CreateThread(0, 0, scan, 0, 0, 0);
    WORD previous = 0;
    for (;;) {
        // input: any controller, buttons on their press
        WORD buttons = 0;
        for (DWORD user = 0; user < 4; ++user) {
            XINPUT_STATE state;
            if (XInputGetState(user, &state) == ERROR_SUCCESS)
                buttons |= state.Gamepad.wButtons;
        }
        WORD pressed = buttons & ~previous;
        previous = buttons;
        e_state state = g_state;
        if (state == _choose) {
            if (pressed & XINPUT_GAMEPAD_DPAD_DOWN && g_selected + 1 < g_source_count)
                ++g_selected;
            if (pressed & XINPUT_GAMEPAD_DPAD_UP && g_selected > 0)
                --g_selected;
            if (pressed & XINPUT_GAMEPAD_A)
                g_state = _confirm;
        } else if (state == _confirm) {
            bool expansion = g_sources[g_selected].expansion;
            if (expansion)
                g_confirm_row = 1;   // only the drive to choose
            else if (pressed & (XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN))
                g_confirm_row ^= 1;
            if (pressed & (XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_DPAD_RIGHT)) {
                if (g_confirm_row == 0) {
                    g_multiplayer_only = !g_multiplayer_only;
                } else {
                    int step = (pressed & XINPUT_GAMEPAD_DPAD_RIGHT) ? 1 : k_target_count - 1;
                    do
                        g_target = (g_target + step) % k_target_count;
                    while (!g_target_available[g_target]);
                }
            }
            if (pressed & XINPUT_GAMEPAD_A) {
                sprintf_s(k_install_dir, sizeof(k_install_dir), "%s\\%s", k_targets[g_target].root, k_install_folder);
                sprintf_s(g_install_launch, sizeof(g_install_launch), "%s\\%s\\default.xex", k_targets[g_target].device,
                          k_install_folder);
                g_cancel = false;
                g_done_bytes = g_total_bytes = 0;
                g_state = _installing;
                CreateThread(0, 0, expansion ? import_expansion : install, 0, 0, 0);
            } else if (pressed & XINPUT_GAMEPAD_B) {
                g_state = _choose;
                g_confirm_row = 0;
            }
        } else if (state == _installing) {
            if (pressed & XINPUT_GAMEPAD_B)
                g_cancel = true;
        } else if (state == _cancelled) {
            if (pressed & XINPUT_GAMEPAD_A)
                g_state = _choose;
        } else if (state == _done && (pressed & XINPUT_GAMEPAD_A)) {
            XLaunchNewImage(g_install_launch, 0);
        }
        if ((pressed & XINPUT_GAMEPAD_B) &&
            (state == _choose || state == _no_source || state == _done || state == _failed || state == _cancelled))
            XLaunchNewImage(XLAUNCH_KEYWORD_DEFAULT_APP, 0);

        // compose the picture on the CPU, then stretch it over the screen
        device->BlockUntilIdle();
        D3DLOCKED_RECT locked;
        screen->LockRect(0, &locked, 0, 0);
        g_pixels = (DWORD *)locked.pBits;
        g_pitch = locked.Pitch / 4;
        draw();
        screen->UnlockRect(0);
        device->Clear(0, 0, D3DCLEAR_TARGET, 0, 1.0f, 0);
        device->SetVertexDeclaration(declaration);
        device->SetVertexShader(vs);
        device->SetPixelShader(ps);
        device->SetTexture(0, screen);
        device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(s_vertex));
        device->Present(0, 0, 0, 0);
    }
}
