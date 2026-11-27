/* Xbox 360 build support: where a function the source does not define yet ends up (tools/gen.py stubs). */
#include <xtl.h>

/* The name of the last stub reached, for a debugger or a crash dump. */
const char *x360_last_stub;

void x360_stub_called(const char *name)
{
    x360_last_stub = name;
    OutputDebugStringA("halo3-x360: reached undefined function ");
    OutputDebugStringA(name);
    OutputDebugStringA("\n");
    for (;;) {
        __debugbreak();
        Sleep(1000);
    }
}
