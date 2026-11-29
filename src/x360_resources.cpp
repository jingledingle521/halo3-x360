// The retail resource sections, from files the installer writes beside the game instead of from this XEX.
//
// The game asks for sections of its own module by name (XGetModuleSection): "00" and "01" (security working memory),
// and the Waves effect presets ("radio_qn", "mix_l360", "occl_qn", "obstr_qn"). The retail XEX carries them; this
// build's distributable XEX must not carry anything of the retail game, so the installer (installer/) copies them out
// of the owner's own default.xex into game:\x360\res\<name>.bin, and thunks.txt sends XGetModuleSection here. A dev
// build whose XEX still embeds them (link.sh, X360_RETAIL_RESOURCES=1) works either way: without the file, the
// module's own section is used.
//
// The title's SPA data ("4D5307E6") is read by the system, not the game, so it cannot come from a file this way.
#include <xtl.h>
#include <string.h>
#include <stdio.h>

extern "C" long __stdcall XexGetModuleSection(HANDLE module, LPCSTR name, PVOID *data, ULONG *size);

namespace {
struct s_resource { char name[16]; void *data; ULONG size; };
s_resource g_resources[12];
CRITICAL_SECTION g_lock;
bool g_lock_ready;

bool load_file(const char *name, void **data, ULONG *size)
{
    char path[96];
    sprintf_s(path, sizeof(path), "game:\\x360\\res\\%s.bin", name);
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    DWORD length = GetFileSize(file, 0);
    // Writable and 128-byte aligned: "00" and "01" are working memory the game clears and fills.
    void *memory = length ? XPhysicalAlloc(length, MAXULONG_PTR, 128, PAGE_READWRITE) : 0;
    DWORD read = 0;
    bool ok = memory && ReadFile(file, memory, length, &read, 0) && read == length;
    CloseHandle(file);
    if (!ok) {
        if (memory)
            XPhysicalFree(memory);
        return false;
    }
    *data = memory;
    *size = length;
    return true;
}
}

extern "C" BOOL WINAPI x360_get_module_section(HANDLE module, LPCSTR name, PVOID *data, ULONG *size)
{
    if (!g_lock_ready) {   // the first calls come from the main thread at start-up
        InitializeCriticalSection(&g_lock);
        g_lock_ready = true;
    }
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < 12; ++i) {
        s_resource &r = g_resources[i];
        if (r.name[0] == 0) {
            if (!name || strlen(name) >= sizeof(r.name) || !load_file(name, &r.data, &r.size))
                break;
            strcpy_s(r.name, sizeof(r.name), name);
        }
        if (strcmp(r.name, name) == 0) {
            *data = r.data;
            if (size)
                *size = r.size;
            LeaveCriticalSection(&g_lock);
            return TRUE;
        }
    }
    LeaveCriticalSection(&g_lock);
    return XexGetModuleSection(module, name, data, size) >= 0;
}
