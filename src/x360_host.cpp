// Xbox 360 host services for the upstream port/sdk sources this build compiles (upstream-sources.txt).
//
// Upstream's replacements for the library code the retail game linked statically (XAudio 1, Bink, XHV) are portable
// and ask their host for a few things: an audio device, a thread, a clock, a log. Upstream has one such file per PC
// host (audio_windows.c, audio_linux.c, xhv_capture_*.c); this is the console's.
//
// Nothing here has been run on hardware yet. Marked "to confirm" where the behaviour is an assumption.
#include <xtl.h>
#include <xaudio2.h>
#include <string.h>

#include "x360_config.h"

extern "C" {
#include "audio/port_audio.h"
#include "audio/audio_host.h"
#include "xhv/xhv_host.h"
}

// ---- log, clock, environment --------------------------------------------------------------------------------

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

// ---- audio device: XAudio2 ----------------------------------------------------------------------------------
// The engine hands over interleaved float frames at 48 kHz, stereo or 5.1. They are converted to 16-bit PCM and
// queued on one XAudio2 source voice; write blocks while four buffers are queued, which is the pacing the sink
// contract asks for (audio_host.h). To confirm: that this console's XAudio2 takes 16-bit PCM in native byte order.

enum {
    k_buffer_count = 8,       // more than can be queued, so a buffer is never rewritten while the voice holds it
    k_buffer_frames = 1024,
    k_queued_limit = 4,
    k_stall_ms = 2000,
};

static IXAudio2 *g_xaudio2;
static IXAudio2MasteringVoice *g_mastering_voice;
static IXAudio2SourceVoice *g_source_voice;
static unsigned g_device_channels;
static unsigned g_next_buffer;
static short g_pcm[k_buffer_count][k_buffer_frames * 6];

static void device_close(void)
{
    if (g_source_voice != 0) {
        g_source_voice->Stop(0, XAUDIO2_COMMIT_NOW);
        g_source_voice->DestroyVoice();
        g_source_voice = 0;
    }
    if (g_mastering_voice != 0) {
        g_mastering_voice->DestroyVoice();
        g_mastering_voice = 0;
    }
    if (g_xaudio2 != 0) {
        g_xaudio2->Release();
        g_xaudio2 = 0;
    }
}

static int device_write(const float *frames, unsigned count)
{
    while (count != 0) {
        unsigned n = count < k_buffer_frames ? count : (unsigned)k_buffer_frames;
        for (unsigned waited = 0;; waited++) {
            XAUDIO2_VOICE_STATE state;
            g_source_voice->GetState(&state);
            if (state.BuffersQueued < k_queued_limit)
                break;
            if (waited >= k_stall_ms)
                return 0;   // the device stopped taking audio
            Sleep(1);
        }
        short *pcm = g_pcm[g_next_buffer];
        g_next_buffer = (g_next_buffer + 1) % k_buffer_count;
        unsigned samples = n * g_device_channels;
        for (unsigned i = 0; i < samples; i++) {
            float value = frames[i] * 32767.0f;
            if (value > 32767.0f)
                value = 32767.0f;
            else if (value < -32768.0f)
                value = -32768.0f;
            pcm[i] = (short)(value < 0.0f ? value - 0.5f : value + 0.5f);
        }
        XAUDIO2_BUFFER buffer;
        memset(&buffer, 0, sizeof(buffer));
        buffer.AudioBytes = samples * sizeof(short);
        buffer.pAudioData = (const BYTE *)pcm;
        if (FAILED(g_source_voice->SubmitSourceBuffer(&buffer)))
            return 0;
        frames += samples;
        count -= n;
    }
    return 1;
}

extern "C" int port_audio_host_open(const char *forced, unsigned channels, port_audio_sink *sink)
{
    (void)forced;
    if (channels != 2 && channels != 6)
        return 0;
    if (FAILED(XAudio2Create(&g_xaudio2, 0, XAUDIO2_DEFAULT_PROCESSOR)))
        return 0;
    WAVEFORMATEX format;
    memset(&format, 0, sizeof(format));
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = (WORD)channels;
    format.nSamplesPerSec = PORT_AUDIO_RATE;
    format.wBitsPerSample = 16;
    format.nBlockAlign = (WORD)(channels * 2);
    format.nAvgBytesPerSec = PORT_AUDIO_RATE * channels * 2;
    if (FAILED(g_xaudio2->CreateMasteringVoice(&g_mastering_voice, XAUDIO2_DEFAULT_CHANNELS, PORT_AUDIO_RATE, 0, 0, 0)) ||
        FAILED(g_xaudio2->CreateSourceVoice(&g_source_voice, &format, 0, XAUDIO2_DEFAULT_FREQ_RATIO, 0, 0, 0)) ||
        FAILED(g_source_voice->Start(0, XAUDIO2_COMMIT_NOW))) {
        device_close();
        return 0;
    }
    g_device_channels = channels;
    g_next_buffer = 0;
    sink->name = "xaudio2";
    sink->channels = channels;
    sink->exact = 0;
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
