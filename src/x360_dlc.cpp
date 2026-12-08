// Expansion maps the installer imported (docs/INSTALL.md), as marketplace content the game can mount.
//
// Halo 3 finds downloadable maps by listing the title's marketplace content (XContentCreateEnumerator, content type
// 2: content_catalogue_tasks.cpp), mounting each package as a drive named after it (XContentCreateEx with the
// package's file name as the root) and reading every *.mapinfo at that drive's root (autosave_queue.cpp); a map's
// .mapinfo names its .map and .blf images beside it. On a console the system lists and mounts only packages that
// are installed and licensed in Content\0000000000000000\4D5307E6\00000002; those still work as on retail.
//
// The installer copies the expansion maps out of the owner's Halo 3: ODST Disc 2 into <game>\dlc\<pack>\ (flat:
// .map, .mapinfo and .blf files). Each folder there is one more package: the marketplace listing gets an entry for
// it after the system's own, and mounting it links the drive "<pack>:" to the folder (ObCreateSymbolicLink);
// closing it removes the link. Everything else goes to the system's functions.
#include <xtl.h>
#include <stdio.h>
#include <string.h>

extern "C" void lan_host_log(const char *text);

namespace {

struct s_ansi_string { USHORT length, maximum_length; const char *buffer; };
struct s_object_attributes { HANDLE root_directory; s_ansi_string *name; ULONG attributes; };

}

extern "C" LONG __stdcall ObCreateSymbolicLink(s_ansi_string *link, s_ansi_string *device);
extern "C" LONG __stdcall ObDeleteSymbolicLink(s_ansi_string *link);
extern "C" LONG __stdcall NtOpenSymbolicLinkObject(HANDLE *link, s_object_attributes *attributes);
extern "C" LONG __stdcall NtQuerySymbolicLinkObject(HANDLE link, s_ansi_string *target, ULONG *returned);
extern "C" LONG __stdcall NtClose(HANDLE handle);

namespace {

const DWORD k_marketplace = 2;
const int k_pack_limit = 8;

struct s_pack {
    char name[XCONTENT_MAX_FILENAME_LENGTH];   // the folder's name: the package's file name and drive name
    char root[XCONTENT_MAX_FILENAME_LENGTH];   // the drive it is mounted as ("" when it is not)
};

CRITICAL_SECTION g_lock;
LONG g_lock_state;   // 0: not made, 1: being made, 2: ready
s_pack g_packs[k_pack_limit];
int g_pack_count;
bool g_listed;
char g_game_device[MAX_PATH];   // where game: points, as a device path ("" when it could not be read)

// The enumerations this file answers: the system's own handle is enumerated and closed at once; the game closes
// this event with CloseHandle when it is done.
struct s_enumeration {
    HANDLE handle;
    XCONTENT_DATA *items;
    DWORD count, position, per_call;
};
s_enumeration g_enumerations[4];

void lock()
{
    if (InterlockedCompareExchange(&g_lock_state, 1, 0) == 0) {
        InitializeCriticalSection(&g_lock);
        InterlockedExchange(&g_lock_state, 2);
    }
    while (g_lock_state != 2)
        Sleep(0);
    EnterCriticalSection(&g_lock);
}

void unlock() { LeaveCriticalSection(&g_lock); }

void log_line(const char *text)
{
    char line[256];
    sprintf_s(line, sizeof(line), "x360: dlc: %s", text);
    lan_host_log(line);
}

// The device path game: is linked to, so a pack's drive can be linked to a folder under it.
void read_game_device()
{
    char link_name[] = "\\??\\game:";
    s_ansi_string name = {(USHORT)strlen(link_name), (USHORT)sizeof(link_name), link_name};
    s_object_attributes attributes = {0, &name, 0x40};   // OBJ_CASE_INSENSITIVE
    HANDLE link = 0;
    if (NtOpenSymbolicLinkObject(&link, &attributes) < 0)
        return;
    char target[MAX_PATH];
    s_ansi_string text = {0, (USHORT)(sizeof(target) - 1), target};
    ULONG returned = 0;
    if (NtQuerySymbolicLinkObject(link, &text, &returned) >= 0 && text.length < sizeof(target)) {
        target[text.length] = 0;
        size_t n = text.length;
        while (n != 0 && target[n - 1] == '\\')
            target[--n] = 0;
        strcpy_s(g_game_device, sizeof(g_game_device), target);
    }
    NtClose(link);
}

// The folders under game:\dlc, once (the installer adds them; the game does not change them while it runs).
void list_packs()
{
    if (g_listed)
        return;
    g_listed = true;
    read_game_device();
    WIN32_FIND_DATAA found;
    HANDLE find = FindFirstFileA("game:\\dlc\\*", &found);
    if (find == INVALID_HANDLE_VALUE)
        return;
    do {
        if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || found.cFileName[0] == '.' ||
            strlen(found.cFileName) >= XCONTENT_MAX_FILENAME_LENGTH || g_pack_count >= k_pack_limit)
            continue;
        char pattern[MAX_PATH];
        sprintf_s(pattern, sizeof(pattern), "game:\\dlc\\%s\\*.mapinfo", found.cFileName);
        WIN32_FIND_DATAA info;
        HANDLE maps = FindFirstFileA(pattern, &info);
        int count = 0;
        if (maps != INVALID_HANDLE_VALUE) {
            do
                count++;
            while (FindNextFileA(maps, &info));
            FindClose(maps);
        }
        if (count == 0)
            continue;
        s_pack &pack = g_packs[g_pack_count++];
        memset(&pack, 0, sizeof(pack));
        strcpy_s(pack.name, sizeof(pack.name), found.cFileName);
        char text[160];
        sprintf_s(text, sizeof(text), "pack %s: %d map(s), in %s\\dlc", pack.name, count,
                  g_game_device[0] ? g_game_device : "game: (device path unknown)");
        log_line(text);
    } while (FindNextFileA(find, &found));
    FindClose(find);
}

s_pack *find_pack(const char *name)
{
    for (int i = 0; i < g_pack_count; i++)
        if (_stricmp(g_packs[i].name, name) == 0)
            return &g_packs[i];
    return 0;
}

s_pack *find_mounted(const char *root)
{
    for (int i = 0; i < g_pack_count; i++)
        if (g_packs[i].root[0] && _stricmp(g_packs[i].root, root) == 0)
            return &g_packs[i];
    return 0;
}

s_enumeration *find_enumeration(HANDLE handle)
{
    for (int i = 0; i < 4; i++)
        if (g_enumerations[i].handle != 0 && g_enumerations[i].handle == handle)
            return &g_enumerations[i];
    return 0;
}

s_enumeration *free_enumeration()
{
    for (int i = 0; i < 4; i++)
        if (g_enumerations[i].handle == 0)
            return &g_enumerations[i];
    return 0;
}

// Completed at once, as XAM completes an overlapped call: XGetOverlappedResult reads these.
DWORD complete(PXOVERLAPPED overlapped, DWORD result, DWORD information)
{
    if (overlapped == 0)
        return result;
    overlapped->InternalHigh = information;
    overlapped->dwExtendedError = result == ERROR_SUCCESS ? S_OK : HRESULT_FROM_WIN32(result);
    MemoryBarrier();
    overlapped->InternalLow = result == ERROR_SUCCESS ? ERROR_SUCCESS : ERROR_FUNCTION_FAILED;
    if (overlapped->hEvent)
        SetEvent(overlapped->hEvent);
    return ERROR_IO_PENDING;
}

void link_drive(const char *root, const char *pack, bool create)
{
    char link_name[64];
    sprintf_s(link_name, sizeof(link_name), "\\??\\%s:", root);
    s_ansi_string link = {(USHORT)strlen(link_name), (USHORT)(strlen(link_name) + 1), link_name};
    ObDeleteSymbolicLink(&link);   // the drive's last mount, or one left from a mount that was not closed
    if (!create)
        return;
    // Where the pack is: under game:'s own device path (read at start, the console's way); in Xenia (which cannot read
    // game:'s target, resolves only device paths and keeps the first link a name gets), under the emulated hard drive
    // the game runs from; or through game: itself. The first one the drive can be opened through is kept.
    char targets[3][MAX_PATH];
    int count = 0;
    if (g_game_device[0])
        sprintf_s(targets[count++], MAX_PATH, "%s\\dlc\\%s", g_game_device, pack);
    sprintf_s(targets[count++], MAX_PATH, "\\Device\\Harddisk0\\Partition1\\dlc\\%s", pack);
    sprintf_s(targets[count++], MAX_PATH, "\\??\\game:\\dlc\\%s", pack);
    char probe[64];
    sprintf_s(probe, sizeof(probe), "%s:\\*.mapinfo", root);
    for (int i = 0; i < count; i++) {
        s_ansi_string device = {(USHORT)strlen(targets[i]), (USHORT)(strlen(targets[i]) + 1), targets[i]};
        LONG status = ObCreateSymbolicLink(&link, &device);
        WIN32_FIND_DATAA found;
        HANDLE find = status >= 0 ? FindFirstFileA(probe, &found) : INVALID_HANDLE_VALUE;
        bool ok = find != INVALID_HANDLE_VALUE;
        if (ok)
            FindClose(find);
        char text[200];
        sprintf_s(text, sizeof(text), "%s %s as %s: (%s, status %08lx)", ok ? "mounted" : "could not mount", pack, root,
                  targets[i], (unsigned long)status);
        log_line(text);
        if (ok)
            return;
        if (status >= 0)
            ObDeleteSymbolicLink(&link);
    }
}

}

extern "C" DWORD x360_XContentCreateEnumerator(DWORD user, XCONTENTDEVICEID device, DWORD type, DWORD flags,
    DWORD items, PDWORD buffer_size, PHANDLE handle)
{
    if (type != k_marketplace)
        return XContentCreateEnumerator(user, device, type, flags, items, buffer_size, handle);
    lock();
    list_packs();
    int count = g_pack_count;
    unlock();
    if (count == 0)
        return XContentCreateEnumerator(user, device, type, flags, items, buffer_size, handle);

    // the system's packages first, read now; then the imported ones
    XCONTENT_DATA *list = (XCONTENT_DATA *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                                     (items + count) * sizeof(XCONTENT_DATA));
    if (list == 0)
        return ERROR_NOT_ENOUGH_MEMORY;
    DWORD total = 0;
    HANDLE system = 0;
    DWORD system_size = 0;
    if (XContentCreateEnumerator(user, device, type, flags, items, &system_size, &system) == ERROR_SUCCESS) {
        DWORD returned = 0;
        while (total < items && XEnumerate(system, list + total, (items - total) * sizeof(XCONTENT_DATA), &returned,
                                           0) == ERROR_SUCCESS && returned != 0)
            total += returned;
        CloseHandle(system);
    }
    lock();
    for (int i = 0; i < g_pack_count && total < items; i++) {
        bool present = false;   // a real package of the same name wins
        for (DWORD k = 0; k < total; k++)
            if (_stricmp(list[k].szFileName, g_packs[i].name) == 0)
                present = true;
        if (present)
            continue;
        XCONTENT_DATA &data = list[total++];
        data.DeviceID = device != XCONTENTDEVICE_ANY ? device : 1;
        data.dwContentType = k_marketplace;
        for (int c = 0; c < XCONTENT_MAX_DISPLAYNAME_LENGTH - 1 && g_packs[i].name[c]; c++)
            data.szDisplayName[c] = (WCHAR)(unsigned char)g_packs[i].name[c];
        strcpy_s(data.szFileName, sizeof(data.szFileName), g_packs[i].name);
    }
    s_enumeration *slot = free_enumeration();
    HANDLE event = slot ? CreateEventA(0, TRUE, FALSE, 0) : 0;
    if (event == 0) {
        unlock();
        HeapFree(GetProcessHeap(), 0, list);
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    slot->handle = event;
    slot->items = list;
    slot->count = total;
    slot->position = 0;
    slot->per_call = items;
    unlock();
    *handle = event;
    if (buffer_size)
        *buffer_size = items * sizeof(XCONTENT_DATA);
    return ERROR_SUCCESS;
}

extern "C" DWORD x360_XEnumerate(HANDLE handle, PVOID buffer, DWORD buffer_size, PDWORD items_returned,
    PXOVERLAPPED overlapped)
{
    lock();
    s_enumeration *e = find_enumeration(handle);
    if (e == 0) {
        unlock();
        return XEnumerate(handle, buffer, buffer_size, items_returned, overlapped);
    }
    DWORD count = 0, result = ERROR_NO_MORE_FILES;
    if (e->position < e->count) {
        count = buffer_size / (DWORD)sizeof(XCONTENT_DATA);
        if (count > e->per_call)
            count = e->per_call;
        if (count > e->count - e->position)
            count = e->count - e->position;
        result = count == 0 ? ERROR_INSUFFICIENT_BUFFER : ERROR_SUCCESS;
        if (count)
            memcpy(buffer, e->items + e->position, count * sizeof(XCONTENT_DATA));
        e->position += count;
    }
    if (e->position >= e->count) {   // all handed over: the list is not needed; the game closes the event
        HeapFree(GetProcessHeap(), 0, e->items);
        e->items = 0;
        e->count = e->position = 0;
        e->handle = 0;
    }
    unlock();
    char text[96];
    sprintf_s(text, sizeof(text), "marketplace listing: %u package(s) handed to the game", (unsigned)count);
    log_line(text);
    if (items_returned)
        *items_returned = count;
    return complete(overlapped, result, count);
}

extern "C" DWORD x360_XContentCreateEx(DWORD user, LPCSTR root, CONST XCONTENT_DATA *data, DWORD flags,
    PDWORD disposition, PDWORD license_mask, SIZE_T cache_size, ULARGE_INTEGER content_size, PXOVERLAPPED overlapped)
{
    if (data == 0 || data->dwContentType != k_marketplace || root == 0)
        return XContentCreateEx(user, root, data, flags, disposition, license_mask, cache_size, content_size, overlapped);
    {
        char text[128];
        sprintf_s(text, sizeof(text), "mount %s as %s:", data->szFileName, root);
        log_line(text);
    }
    lock();
    list_packs();
    s_pack *pack = find_pack(data->szFileName);
    if (pack == 0) {
        unlock();
        return XContentCreateEx(user, root, data, flags, disposition, license_mask, cache_size, content_size, overlapped);
    }
    link_drive(root, pack->name, true);
    strcpy_s(pack->root, sizeof(pack->root), root);
    unlock();
    if (disposition)
        *disposition = XCONTENT_OPENED_EXISTING;
    if (license_mask)
        *license_mask = 0xFFFFFFFF;
    return complete(overlapped, ERROR_SUCCESS, XCONTENT_OPENED_EXISTING);
}

extern "C" DWORD x360_XContentClose(LPCSTR root, PXOVERLAPPED overlapped)
{
    lock();
    s_pack *pack = root ? find_mounted(root) : 0;
    if (pack == 0) {
        unlock();
        return XContentClose(root, overlapped);
    }
    link_drive(pack->root, pack->name, false);
    pack->root[0] = 0;
    unlock();
    return complete(overlapped, ERROR_SUCCESS, 0);
}
