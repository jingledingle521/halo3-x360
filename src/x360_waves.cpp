// The Waves DSP modules on the console (docs/MEMORY.md).
//
// sound_xaudio_xenon.cpp loads four Waves DLLs from the game's folder (WavesLibDLL, WaveShell-Xbox, waves\L360,
// waves\Q10) and imports their exports by ordinal. Loaded for real they are about 2 MB of PowerPC images, which the
// console's memory does not have room for next to the PC port's software audio engine. The port has host stand-ins
// for all four (upstream port/sdk/audio/waves_bypass.c): the Q10 equalizer and the L360 limiter run from the same
// retail presets the DLLs read, and report the versions the game checks. The console uses those.
//
// HALO3_WAVES_DLL=1 in halo3_x360.ini loads the real DLLs instead (as retail does), to compare.
#include <xtl.h>
#include "x360_config.h"

extern "C" void *port_waves_load_library(const char *name);
extern "C" void *port_waves_get_procedure(void *module, const char *name);

static bool use_dlls()
{
    const char *value = x360_config("HALO3_WAVES_DLL");
    return value != 0 && value[0] == '1';
}

extern "C" void *x360_waves_load_library(const char *name)
{
    if (use_dlls())
        return LoadLibraryA(name);
    return port_waves_load_library(name);
}

extern "C" void *x360_waves_get_procedure(void *module, const char *name)
{
    if (use_dlls())
        return (void *)GetProcAddress((HMODULE)module, name);
    return port_waves_get_procedure(module, name);
}
