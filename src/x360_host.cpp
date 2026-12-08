// Xbox 360 host services for the upstream port/sdk sources this build compiles (upstream-sources.txt).
//
// Upstream's replacements for the library code the retail game linked statically (XAudio 1, Bink, XHV) are portable
// and ask their host for a few things: an audio device, a thread, a clock, a log. Upstream has one such file per PC
// host (audio_windows.c, audio_linux.c, xhv_capture_*.c); this is the console's.
//
// Nothing here has been run on hardware yet. Marked "to confirm" where the behaviour is an assumption.
#include <xtl.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "x360_config.h"

extern "C" {
#include "audio/port_audio.h"
#include "audio/audio_host.h"
#include "xhv/xhv_host.h"
}

// ---- log, clock, environment --------------------------------------------------------------------------------

extern "C" void x360_memory_checkpoint(unsigned system_index);   // free physical memory, to the debug output

static void host_log(const char *text)
{
    OutputDebugStringA(text);
}

static unsigned long long host_time_us(void)
{
    LARGE_INTEGER count, frequency;
    QueryPerformanceCounter(&count);
    QueryPerformanceFrequency(&frequency);
    unsigned long long seconds = (unsigned long long)(count.QuadPart / frequency.QuadPart);
    unsigned long long rest = (unsigned long long)(count.QuadPart % frequency.QuadPart);
    return seconds * 1000000ull + rest * 1000000ull / (unsigned long long)frequency.QuadPart;
}

extern "C" void PORT_MS_ABI port_write_error(const char *text) { host_log(text); }
extern "C" void PORT_MS_ABI port_audio_log(const char *text) { host_log(text); }
extern "C" void xhv_host_log(const char *text) { host_log(text); }

// The console has no environment: the names upstream reads from it come from game:\halo3_x360.ini (x360_config.cpp).
extern "C" int PORT_MS_ABI port_audio_getenv(const char *name, char *value, unsigned capacity)
{
    const char *found = x360_config(name);
    if (capacity == 0)
        return 0;
    value[0] = 0;
    if (found == 0)
        return 0;
    unsigned length = (unsigned)strlen(found);
    if (length > capacity - 1)
        length = capacity - 1;
    memcpy(value, found, length);
    value[length] = 0;
    return 1;
}
extern "C" const char *xhv_host_getenv(const char *name) { return x360_config(name); }

extern "C" unsigned long long port_audio_host_time_us(void) { return host_time_us(); }
extern "C" void port_audio_host_sleep_us(unsigned microseconds) { Sleep(microseconds < 1000 ? 1 : microseconds / 1000); }
extern "C" unsigned xhv_host_time_ms(void) { return (unsigned)(host_time_us() / 1000ull); }
extern "C" void xhv_host_sleep_ms(unsigned milliseconds) { Sleep(milliseconds); }

// ---- threads ------------------------------------------------------------------------------------------------
// One audio drain thread and one voice capture thread. Hardware threads 5 and 4 are a guess at ones the game leaves
// lightly used: to confirm against the game's own thread table.

struct s_host_thread {
    HANDLE handle;
    void (*main)(void);
    DWORD processor;
};
static s_host_thread g_audio_thread = {0, 0, 5};
static s_host_thread g_voice_thread = {0, 0, 4};

static DWORD WINAPI host_thread_entry(void *parameter)
{
    s_host_thread *thread = (s_host_thread *)parameter;
    XSetThreadProcessor(GetCurrentThread(), thread->processor);
    thread->main();
    return 0;
}

static int host_thread_start(s_host_thread *thread, void (*main)(void))
{
    thread->main = main;
    thread->handle = CreateThread(0, 0x10000, host_thread_entry, thread, 0, 0);
    return thread->handle != 0;
}

static void host_thread_join(s_host_thread *thread)
{
    if (thread->handle != 0) {
        WaitForSingleObject(thread->handle, INFINITE);
        CloseHandle(thread->handle);
        thread->handle = 0;
    }
}

extern "C" void port_audio_host_thread_start(void (*main)(void)) { host_thread_start(&g_audio_thread, main); }
extern "C" void port_audio_host_thread_join(void) { host_thread_join(&g_audio_thread); }
extern "C" int xhv_host_thread_start(void (*main)(void)) { return host_thread_start(&g_voice_thread, main); }
extern "C" void xhv_host_thread_join(void) { host_thread_join(&g_voice_thread); }

// ---- audio device: the kernel's render driver ---------------------------------------------------------------
// The console's audio hardware takes one frame of 256 samples per channel every 5.33 ms (48 kHz), six channels
// (front left, front right, centre, LFE, surround left, surround right), each channel's 256 floats one after another.
// XAudio2 itself sits on this interface; going to it directly saves the XAudio2 library (300 KB of code), which the
// memory budget needs. The kernel calls the registered client once per frame; the client submits the next frame the
// engine has written, or silence. The engine's write blocks while the ring is full: that is the pacing the sink
// contract asks for (audio_host.h). Interface as the console's XAudio2 uses it (not declared in the XDK headers).
extern "C" LONG NTAPI XAudioRegisterRenderDriverClient(const DWORD *client, DWORD *driver);
extern "C" LONG NTAPI XAudioUnregisterRenderDriverClient(DWORD driver);
extern "C" LONG NTAPI XAudioSubmitRenderDriverFrame(DWORD driver, const float *samples);

enum {
    k_frame_samples = 256,
    k_ring_frames = 16,       // 85 ms
    k_stall_ms = 2000,
};

static DWORD g_render_driver;
static DWORD g_render_client[2];
static unsigned g_device_channels;
static float g_ring[k_ring_frames][6 * k_frame_samples];
static float g_silence[6 * k_frame_samples];
static volatile LONG g_ring_read, g_ring_write;   // frames; written by the client and by the engine only
static unsigned g_fill;                           // samples of the frame being filled

static void __cdecl render_client(void *context)
{
    (void)context;
    LONG read = g_ring_read;
    if (read != g_ring_write) {
        __lwsync();
        XAudioSubmitRenderDriverFrame(g_render_driver, g_ring[read % k_ring_frames]);
        __lwsync();
        g_ring_read = read + 1;
    } else {
        XAudioSubmitRenderDriverFrame(g_render_driver, g_silence);
    }
}

static void device_close(void)
{
    if (g_render_driver != 0) {
        XAudioUnregisterRenderDriverClient(g_render_driver);
        g_render_driver = 0;
    }
}

static int device_write(const float *frames, unsigned count)
{
    while (count != 0) {
        for (unsigned waited = 0; g_ring_write - g_ring_read >= k_ring_frames; waited++) {
            if (waited >= k_stall_ms)
                return 0;   // the device stopped taking audio
            Sleep(1);
        }
        float *frame = g_ring[g_ring_write % k_ring_frames];
        while (count != 0 && g_fill < k_frame_samples) {
            for (unsigned c = 0; c < 6; c++)
                frame[c * k_frame_samples + g_fill] = c < g_device_channels ? frames[c] : 0.0f;
            frames += g_device_channels;
            count--;
            g_fill++;
        }
        if (g_fill == k_frame_samples) {
            g_fill = 0;
            __lwsync();
            g_ring_write = g_ring_write + 1;
        }
    }
    return 1;
}

extern "C" int port_audio_host_open(const char *forced, unsigned channels, port_audio_sink *sink)
{
    (void)forced;
    if (channels != 2 && channels != 6)
        return 0;
    g_device_channels = channels;
    g_ring_read = g_ring_write = 0;
    g_fill = 0;
    g_render_client[0] = (DWORD)render_client;
    g_render_client[1] = 0;
    if (XAudioRegisterRenderDriverClient(g_render_client, &g_render_driver) < 0 || g_render_driver == 0) {
        g_render_driver = 0;
        return 0;
    }
    x360_memory_checkpoint(1001);   // the render driver client registered
    sink->name = "render driver";
    sink->channels = channels;
    sink->feed = port_audio_padded;   // a real-time device: a full chunk each write (upstream's exact = 0 before v0.10)
    sink->write = device_write;
    sink->close = device_close;
    return 1;
}

// Upstream can also write its output to a WAV file, chosen by an environment variable: not offered on the console.
extern "C" void *port_audio_host_file_create(const char *path) { (void)path; return 0; }
extern "C" int port_audio_host_file_write(void *file, const void *data, unsigned bytes) { (void)file; (void)data; (void)bytes; return 0; }
extern "C" void port_audio_host_file_update_header(void *file, const void *header, unsigned bytes) { (void)file; (void)header; (void)bytes; }
extern "C" void port_audio_host_file_close(void *file) { (void)file; }

// The XAudio 1 debug switches: nothing to switch.
extern "C" void XAudioSetDebugFlags(DWORD flags) { (void)flags; }
extern "C" void XAudioSetDebugPrintLevel(int level) { (void)level; }

// ---- voice capture ------------------------------------------------------------------------------------------
// No microphone yet: the voice engine runs and plays what it receives, and sends nothing.

extern "C" unsigned xhv_host_mic_device(char *out, unsigned capacity)
{
    static const char off[] = "off";
    if (capacity >= sizeof(off))
        memcpy(out, off, sizeof(off));
    else if (capacity != 0)
        out[0] = 0;
    return sizeof(off) - 1;
}
extern "C" unsigned xhv_host_capture_devices(xhv_capture_device *out, unsigned capacity) { (void)out; (void)capacity; return 0; }
extern "C" int xhv_host_capture_open(const char *device_id, const char **backend)
{
    (void)device_id;
    if (backend != 0)
        *backend = "none";
    host_log("halo3-x360: voice capture is not implemented; microphone off\n");
    return 0;
}
extern "C" int xhv_host_capture_read(short *pcm, unsigned samples) { (void)pcm; (void)samples; return -1; }
extern "C" void xhv_host_capture_close(void) {}

// ---- video --------------------------------------------------------------------------------------------------
// Upstream's Bink reader tells its PC renderer which texture memory it just wrote, so the renderer can upload it.
// The console's textures are the memory the decoder wrote. To confirm: that nothing else (a cache flush) is needed.
extern "C" void PORT_MS_ABI port_vk_texels_written(const void *base, unsigned int size) { (void)base; (void)size; }

#pragma code_seg(".xtext")   // see link.sh: code that can live after the retail data image
// ---- diagnostics ----------------------------------------------------------------------------------------------
// thunks.txt sends the game's XHashMemoryUpdate (and the XDK's ...SHA1Deprecated, which the security code calls) here.
// Xenia reports a bad guest pointer as a host crash with no guest address, and its log thread loses the last lines;
// so a hash of memory that is not mapped is reported and the thread parked instead.
extern "C" void *_ReturnAddress(void);
#pragma intrinsic(_ReturnAddress)
extern "C" VOID WINAPI XeCryptShaUpdate(PVOID state, CONST VOID *memory, DWORD size);

static bool x360_mapped(const void *memory, DWORD size)
{
    unsigned a = (unsigned)memory;
    if (a >= 0x82000000u && a + size <= 0x84000000u)   // the image: Xenia does not report a protection there
        return true;
    for (unsigned page = a & ~0xfffu; page < a + size; page += 0x1000u)
        if (XQueryMemoryProtect((LPVOID)page) == 0)
            return false;
    return true;
}

extern "C" VOID WINAPI x360_hash_update(PVOID state, CONST VOID *memory, DWORD size)
{
    if (!x360_mapped(memory, size)) {
        char text[256];
        sprintf_s(text, sizeof(text), "x360: hash of memory that is not mapped: %08x size %08x from %08x; thread parked\n",
                  (unsigned)memory, (unsigned)size, (unsigned)_ReturnAddress());
        host_log(text);
        for (;;)
            Sleep(1000);
    }
    XeCryptShaUpdate(state, memory, size);
}

// Main-thread sampler (diagnostics for Xenia, which cannot show where a guest thread is). A thread started before
// main() looks at the main thread's stack every 10 seconds and logs the deepest chain of linked frames that still
// reaches the start-up frames: for a thread that spins or waits, that is where it is (frames left below the live
// ones by earlier calls can show up too; a chain that stays the same over several samples is the live one).
// Enabled by HALO3_X360_SAMPLER=1 in halo3_x360.ini.
extern "C" volatile unsigned x360_probe[8] = { 0 };   // counters a diagnostic unit edit may bump
extern "C" volatile float x360_probe_f[16] = { 0 };  // values a diagnostic unit edit may record

// Free physical memory after each game system's initialize (game.cpp calls it): the console's budget is tight
// (the image beside the game's fixed 423 MiB block), and this shows what each system takes, in the debug output.
extern "C" volatile unsigned x360_audio_heap[3] = { 0 };
// The most outputs and channel-map entries the game asks a voice for (xaudio_engine.cpp set_outputs): source voices
// [0], [1], submix and mastering voices [2], [3]. Sizes the voice record's routing table (docs/MEMORY.md).
extern "C" volatile unsigned x360_audio_routes[4] = { 0 };
// The audio engine's allocations by calling site (return address; resolve with build/link/pass2.map), logged after
// sound start-up (checkpoint 1020).
static struct { unsigned site, bytes, count; } g_x360_audio_sites[24];
extern "C" void x360_audio_site(void *site, unsigned bytes)
{
    for (int i = 0; i < 24; ++i) {
        if (g_x360_audio_sites[i].site == (unsigned)site || g_x360_audio_sites[i].site == 0) {
            g_x360_audio_sites[i].site = (unsigned)site;
            g_x360_audio_sites[i].bytes += bytes;
            g_x360_audio_sites[i].count++;
            return;
        }
    }
}   // the software XAudio engine's heap use (xaudio_engine.cpp)
extern "C" void x360_memory_checkpoint(unsigned system_index)
{
    static SIZE_T s_last;
    MEMORYSTATUS status;
    status.dwLength = sizeof(status);
    GlobalMemoryStatus(&status);
    char text[160];
    sprintf_s(text, sizeof(text), "x360: memory after system %u: %u KB free (%d KB); audio heap %u KB in %u, largest %u%c",
              system_index, (unsigned)(status.dwAvailPhys >> 10),
              s_last ? (int)((long long)status.dwAvailPhys - (long long)s_last) / 1024 : 0, x360_audio_heap[0] >> 10,
              x360_audio_heap[1], x360_audio_heap[2], 10);
    host_log(text);
    if (system_index == 1020) {
        for (int i = 0; i < 24 && g_x360_audio_sites[i].site; ++i) {
            sprintf_s(text, sizeof(text), "x360: audio heap site %08x: %u KB in %u%c", g_x360_audio_sites[i].site,
                      g_x360_audio_sites[i].bytes >> 10, g_x360_audio_sites[i].count, 10);
            host_log(text);
        }
    }
    s_last = status.dwAvailPhys;
}
static const unsigned *g_x360_main_stack_top;      // a start-up frame of the main thread, found from a local
static const unsigned *g_x360_main_stack_low;

static bool x360_code_address(unsigned a) { return a >= 0x82080000u && a < 0x82720000u && !(a & 3); }

static bool x360_stack_word(const unsigned *p) { return p >= g_x360_main_stack_low && p < g_x360_main_stack_top + 0x400; }

// Number of frames from p up to the start-up frames (0 if the chain breaks before).
static int x360_chain_length(const unsigned *p, unsigned *out, int capacity)
{
    int n = 0;
    while (x360_stack_word(p)) {
        unsigned back = *p;
        if (back <= (unsigned)p || back - (unsigned)p > 0x30000 || (back & 7) || !x360_stack_word((const unsigned *)back))
            return 0;
        unsigned lr = *(const unsigned *)(back - 8);
        if ((const unsigned *)back >= g_x360_main_stack_top)
            return n;
        if (!x360_code_address(lr))
            return 0;
        if (n < capacity)
            out[n] = lr;
        ++n;
        p = (const unsigned *)back;
    }
    return 0;
}

static DWORD WINAPI x360_main_stack_sampler(LPVOID)
{
    // Every 20 s: each chain that starts at a frame no lower chain already went through, lowest first (the live one
    // is the one whose frames keep their contents; leftovers of earlier, deeper calls sit below it).
    for (int tick = 1;; ++tick) {
        Sleep(20000);
        {   // free physical memory during play: a leak, or a drop just before the freeze, shows here
            static SIZE_T s_lowest = ~(SIZE_T)0, s_previous;
            MEMORYSTATUS status;
            status.dwLength = sizeof(status);
            GlobalMemoryStatus(&status);
            if (status.dwAvailPhys < s_lowest)
                s_lowest = status.dwAvailPhys;
            char text[160];
            sprintf_s(text, sizeof(text),
                      "x360: free %ds: %u KB (%+d KB), lowest %u KB; audio heap %u KB; routes %u/%u %u/%u%c", tick * 20,
                      (unsigned)(status.dwAvailPhys >> 10),
                      s_previous ? (int)(((long long)status.dwAvailPhys - (long long)s_previous) / 1024) : 0,
                      (unsigned)(s_lowest >> 10), x360_audio_heap[0] >> 10, x360_audio_routes[0], x360_audio_routes[1],
                      x360_audio_routes[2], x360_audio_routes[3], 10);
            host_log(text);
            s_previous = status.dwAvailPhys;
        }
        {
            char text[160];
            sprintf_s(text, sizeof(text), "x360: probe %u %u %u %u %u %u %u node %u\n", x360_probe[0], x360_probe[1],
                      x360_probe[2], x360_probe[3], x360_probe[4], x360_probe[5], x360_probe[6], x360_probe[7]);
            host_log(text);
            for (int row = 0; row < 16; row += 4) {
                sprintf_s(text, sizeof(text), "x360: probe_f[%d] %g %g %g %g\n", row, x360_probe_f[row],
                          x360_probe_f[row + 1], x360_probe_f[row + 2], x360_probe_f[row + 3]);
                host_log(text);
            }
        }
        {   // Havok's thread memory object of the main thread (the value it puts in its TLS slot), and its vtable
            const char *dump = x360_config("HALO3_X360_DUMP");
            unsigned at = dump ? strtoul(dump, 0, 16) : 0;
            for (int row = 0; at && row < 6; ++row) {
                const unsigned *w = (const unsigned *)(at + row * 32);
                if (row == 4)
                    w = (const unsigned *)*(const unsigned *)at;   // the vtable
                if (!x360_mapped(w, 32))
                    break;
                char text[160];
                sprintf_s(text, sizeof(text), "x360: dump %08x: %08x %08x %08x %08x %08x %08x %08x %08x\n", (unsigned)w,
                          w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7]);
                host_log(text);
            }
        }
        const unsigned *seen[64];
        int seen_count = 0, printed = 0;
        for (const unsigned *p = g_x360_main_stack_low; p < g_x360_main_stack_top && printed < 6; p += 2) {
            bool known = false;
            for (int i = 0; i < seen_count && !known; ++i)
                known = seen[i] == p;
            unsigned chain[24];
            int n = known ? 0 : x360_chain_length(p, chain, 24);
            if (n < 2)
                continue;
            char text[400];
            int len = sprintf_s(text, sizeof(text), "x360: sample %ds sp %08x:", tick * 20, (unsigned)p);
            for (int i = 0; i < n && i < 24 && len < (int)sizeof(text) - 12; ++i)
                len += sprintf_s(text + len, sizeof(text) - len, " %08x", chain[i]);
            sprintf_s(text + len, sizeof(text) - len, "\n");
            host_log(text);
            ++printed;
            // Only frames on the main stack, going up: the main thread keeps running, so a word read here can already
            // be something else, and following it anywhere else read guest memory at random (in Xenia that wedged
            // this thread on a load and the game with it: the first two "physics freezes" there).
            for (const unsigned *q = (const unsigned *)*p, *below = p;
                 seen_count < 64 && q > below && q < g_x360_main_stack_top && !((unsigned)q & 7) && x360_stack_word(q);
                 below = q, q = (const unsigned *)*q)
                seen[seen_count++] = q;
        }
    }
}

static int x360_start_main_stack_sampler()
{
    const char *on = x360_config("HALO3_X360_SAMPLER");
    if (!on || on[0] != '1')
        return 0;
    volatile unsigned marker = 0;
    g_x360_main_stack_top = (const unsigned *)&marker;
    g_x360_main_stack_low = (const unsigned *)(((unsigned)&marker - 0x3F000u) & ~0xFFFu);
    while (XQueryMemoryProtect((LPVOID)g_x360_main_stack_low) == 0 && g_x360_main_stack_low < g_x360_main_stack_top)
        g_x360_main_stack_low += 0x400;
    CreateThread(0, 0x4000, x360_main_stack_sampler, 0, 0, 0);
    return 1;
}
static int g_x360_main_stack_sampler_started = x360_start_main_stack_sampler();
// Free physical memory before main (checkpoint 1000): the image and the C runtime are in, nothing of the game yet.
static int g_x360_memory_at_start = (x360_memory_checkpoint(1000), 0);

// ---- stuck detector: the owner's physics freeze (movement stops until a respawn) --------------------------------
// players.cpp calls this every tick for each player's unit (role 0) and the vehicle it rides (role 1), with the
// object's fields. When the stick is pushed (or the right trigger, for a vehicle) and the unit has moved less than 2 cm
// for 45 ticks (1.5 s), its physics state goes to the debug output ("x360: STUCK"), again every 5 s while it lasts,
// and "x360: unstuck" when it moves again.
// With each STUCK, the object's header (16 bytes), its whole datum and its Havok component (144 bytes) are dumped
// next to the same bytes taken the last time it moved under the stick ("good"), as "x360: dump" rows: rows that are
// the same in both are printed once, rows that differ twice (good, then stuck). tools/stuck_diff.py lines them up.
namespace {
const unsigned k_stuck_object_max = 0x800;
struct s_stuck_snapshot { long object_index; long game_time; unsigned object_size; unsigned char header[16];
                          unsigned char object[k_stuck_object_max]; unsigned char havok[144]; bool havok_valid; };
struct s_stuck_track { float position[3]; int still_ticks; bool stuck; long since; s_stuck_snapshot good; };
s_stuck_track g_stuck[4][2];
s_stuck_snapshot g_stuck_now;

void stuck_snapshot(s_stuck_snapshot &s, long object_index, long game_time, const void *header, const void *object,
                    unsigned object_size, const void *havok_component)
{
    s.object_index = object_index;
    s.game_time = game_time;
    s.object_size = object_size && object_size <= k_stuck_object_max ? object_size : k_stuck_object_max;
    memcpy(s.header, header, sizeof(s.header));
    memset(s.object, 0, sizeof(s.object));
    if (x360_mapped(object, s.object_size))
        memcpy(s.object, object, s.object_size);
    s.havok_valid = havok_component && x360_mapped(havok_component, sizeof(s.havok));
    if (s.havok_valid)
        memcpy(s.havok, havok_component, sizeof(s.havok));
}

void stuck_dump_block(const char *what, const unsigned char *good, const unsigned char *now, unsigned size, bool good_valid)
{
    char text[200];
    for (unsigned at = 0; at < size; at += 16) {
        const unsigned *n = (const unsigned *)(now + at);
        const unsigned *g = (const unsigned *)(good + at);
        bool same = good_valid && memcmp(good + at, now + at, 16) == 0;
        if (good_valid && !same) {
            sprintf_s(text, sizeof(text), "x360: dump %s %04x good %08x %08x %08x %08x%c", what, at, g[0], g[1], g[2], g[3], 10);
            host_log(text);
        }
        sprintf_s(text, sizeof(text), "x360: dump %s %04x %s %08x %08x %08x %08x%c", what, at, same ? "same" : "now ", n[0], n[1],
                  n[2], n[3], 10);
        host_log(text);
    }
}

void stuck_dump(const s_stuck_snapshot &good, const s_stuck_snapshot &now)
{
    bool good_valid = good.object_index == now.object_index && good.object_size == now.object_size;
    char text[160];
    sprintf_s(text, sizeof(text), "x360: dump begin object %08lx size %x good tick %ld (%s) now tick %ld%c", now.object_index,
              now.object_size, good.game_time, good_valid ? "same object" : "none", now.game_time, 10);
    host_log(text);
    stuck_dump_block("header", good.header, now.header, sizeof(now.header), good_valid);
    stuck_dump_block("object", good.object, now.object, now.object_size, good_valid);
    if (now.havok_valid)
        stuck_dump_block("havok", good.havok, now.havok, sizeof(now.havok), good_valid && good.havok_valid);
    host_log("x360: dump end\n");
}
}

extern "C" void x360_stuck_sample(long player, long role, long object_index, const float *position, const float *velocity,
                                  unsigned long flags, long parent, long havok, long last_motion, unsigned long physics_flags,
                                  unsigned rest, long game_time, const void *header, const void *object, unsigned object_size,
                                  const void *havok_component)
{
    if (player < 0 || player > 3 || role < 0 || role > 1)
        return;
    s_stuck_track &t = g_stuck[player][role];
    XINPUT_STATE pad;
    memset(&pad, 0, sizeof(pad));
    bool pushing = XInputGetState((DWORD)player, &pad) == ERROR_SUCCESS &&
                   (pad.Gamepad.sThumbLX > 16000 || pad.Gamepad.sThumbLX < -16000 || pad.Gamepad.sThumbLY > 16000 ||
                    pad.Gamepad.sThumbLY < -16000 || pad.Gamepad.bRightTrigger > 128);
    float dx = position[0] - t.position[0], dy = position[1] - t.position[1], dz = position[2] - t.position[2];
    const char *what = 0;
    if (dx * dx + dy * dy + dz * dz > 0.02f * 0.02f) {
        memcpy(t.position, position, sizeof(t.position));
        t.still_ticks = 0;
        if (pushing && !t.stuck && (t.good.object_index != object_index || game_time - t.good.game_time >= 30))
            stuck_snapshot(t.good, object_index, game_time, header, object, object_size, havok_component);
        if (t.stuck) {
            what = "unstuck";
            t.stuck = false;
        }
    } else if (!pushing) {
        t.still_ticks = 0;
    } else if (++t.still_ticks == 45) {
        t.stuck = true;
        t.since = game_time;
        what = "STUCK";
    } else if (t.stuck && t.still_ticks % 150 == 0) {
        what = "STUCK";
    }
    if (!what)
        return;
    char text[400];
    sprintf_s(text, sizeof(text),
              "x360: %s player %ld %s %08lx tick %ld (since %ld): pos %.2f %.2f %.2f vel %.3f %.3f %.3f flags %08lx parent %08lx "
              "havok %08lx last_motion %ld physics_flags %08lx rest %04x%c",
              what, player, role ? "vehicle" : "unit", object_index, game_time, t.since, position[0], position[1], position[2],
              velocity[0], velocity[1], velocity[2], flags, parent, havok, last_motion, physics_flags, rest, 10);
    host_log(text);
    if (what[0] == 'S' && t.still_ticks == 45) {   // the first report of each stuck spell: the bytes, next to the good ones
        stuck_snapshot(g_stuck_now, object_index, game_time, header, object, object_size, havok_component);
        stuck_dump(t.good, g_stuck_now);
    }
}

// ---- crash handling: log the fault, then go back to the dashboard (Aurora) ----------------------------------------
// upstream's main() catches what reaches it and spins forever (main_halt_and_spin_forever), which on the console means
// a power cycle. Here the fault is logged to the debug output (XBDM delivers it to the PC: tools/loadwatch.py) with a
// call chain (resolve the addresses with build/link/pass2.map), and the console relaunches the default application,
// which Dashlaunch makes Aurora. HALO3_X360_HALT_ON_CRASH=1 in halo3_x360.ini keeps the old halt (to inspect with a
// debugger). shell_xenon.cpp's __except calls these (unit-edits.json); other threads reach the unhandled filter.
extern "C" LONG x360_crash_filter(DWORD code, EXCEPTION_POINTERS *info)
{
    char text[192];
    unsigned pc = 0, lr = 0, sp = 0, address = 0;
    if (info && info->ContextRecord) {
        pc = (unsigned)info->ContextRecord->Iar;
        lr = (unsigned)info->ContextRecord->Lr;
        sp = (unsigned)info->ContextRecord->Gpr1;
    }
    if (info && info->ExceptionRecord && info->ExceptionRecord->NumberParameters >= 2)
        address = (unsigned)info->ExceptionRecord->ExceptionInformation[1];
    sprintf_s(text, sizeof(text), "x360: CRASH code=%08x pc=%08x lr=%08x sp=%08x address=%08x thread=%08x\n", (unsigned)code, pc,
              lr, sp, address, (unsigned)GetCurrentThreadId());
    host_log(text);
    // The back chain: each frame's first word is the caller's frame, whose word -8 is the return address.
    unsigned frame = sp;
    for (int depth = 0; depth < 24 && frame; ++depth) {
        if (frame & 7 || XQueryMemoryProtect((LPVOID)frame) == 0)
            break;
        unsigned back = *(const unsigned *)frame;
        if (back <= frame || back - frame > 0x40000 || XQueryMemoryProtect((LPVOID)(back - 8)) == 0)
            break;
        unsigned ret = *(const unsigned *)(back - 8);
        sprintf_s(text, sizeof(text), "x360: CRASH frame %2d ret=%08x\n", depth, ret);
        host_log(text);
        frame = back;
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

// main_halt_and_display_errors (main.cpp, unit-edits.json) calls this first: the game is about to show its "disc
// unreadable" screen, which about ten different failures lead to (a tag resource page, the font cache, game state,
// ...). Logs who called it, the call chain and the free memory, so the PC can tell which (tools/loadwatch.py).
// Networking diagnostics from game units (unit-edits.json): "x360 net: ..." lines, the first 3000 of a run.
extern "C" void x360_net_logf(const char *format, ...)
{
    static volatile LONG s_count;
    if (InterlockedIncrement(&s_count) > 3000)
        return;
    char text[320];
    int length = sprintf_s(text, sizeof(text), "x360 net: ");
    va_list arguments;
    va_start(arguments, format);
    vsprintf_s(text + length, sizeof(text) - length - 2, format, arguments);
    va_end(arguments);
    strcat_s(text, sizeof(text), "\n");
    host_log(text);
}

extern "C" VOID NTAPI RtlCaptureContext(PCONTEXT context);   // xboxkrnl; not declared by the XDK's headers

extern "C" void x360_report_halt(void *caller)
{
    char text[192];
    MEMORYSTATUS status;
    status.dwLength = sizeof(status);
    GlobalMemoryStatus(&status);
    sprintf_s(text, sizeof(text), "x360: HALT (disc unreadable screen) from %08x, %u KB free, audio heap %u KB%c",
              (unsigned)caller, (unsigned)(status.dwAvailPhys >> 10), x360_audio_heap[0] >> 10, 10);
    host_log(text);
    CONTEXT context;
    memset(&context, 0, sizeof(context));
    RtlCaptureContext(&context);
    unsigned frame = (unsigned)context.Gpr1;
    for (int depth = 0; depth < 24 && frame; ++depth) {
        if (frame & 7 || XQueryMemoryProtect((LPVOID)frame) == 0)
            break;
        unsigned back = *(const unsigned *)frame;
        if (back <= frame || back - frame > 0x40000 || XQueryMemoryProtect((LPVOID)(back - 8)) == 0)
            break;
        sprintf_s(text, sizeof(text), "x360: HALT frame %2d ret=%08x%c", depth, *(const unsigned *)(back - 8), 10);
        host_log(text);
        frame = back;
    }
}

extern "C" void x360_crash_exit(void)
{
    const char *halt = x360_config("HALO3_X360_HALT_ON_CRASH");
    if (halt && halt[0] == '1') {
        host_log("x360: CRASH halting (HALO3_X360_HALT_ON_CRASH=1)\n");
        for (;;)
            Sleep(1000);
    }
    host_log("x360: CRASH returning to the dashboard\n");
    XLaunchNewImage(XLAUNCH_KEYWORD_DEFAULT_APP, 0);
    for (;;)
        Sleep(1000);
}

static LONG WINAPI x360_unhandled_exception(EXCEPTION_POINTERS *info)
{
    x360_crash_filter(info && info->ExceptionRecord ? info->ExceptionRecord->ExceptionCode : 0, info);
    x360_crash_exit();
    return EXCEPTION_EXECUTE_HANDLER;
}
static LPTOP_LEVEL_EXCEPTION_FILTER g_x360_previous_filter = SetUnhandledExceptionFilter(x360_unhandled_exception);

#pragma code_seg()
