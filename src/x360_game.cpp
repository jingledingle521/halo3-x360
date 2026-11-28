// Game functions the source does not define, written from what the retail code does.
//
// In the retail game these are pieces of the XDK 6130 Direct3D headers that the compiler emitted out of line. They
// write the 6130 device layout at fixed offsets, so they are done here through the installed XDK's own functions
// instead of being copied. Nothing here has been run on hardware yet.
#include <xtl.h>

// The game's packed blend state is the SDK's D3DBLENDSTATE, one 32-bit word.
struct blend_state_value { int value; };
typedef char blend_state_is_one_word[sizeof(D3DBLENDSTATE) == sizeof(blend_state_value) ? 1 : -1];

static void set_blend_state(D3DDevice *device, unsigned long index, unsigned long packed)
{
    D3DBLENDSTATE state;
    *(DWORD *)&state = packed;
    D3DDevice_SetBlendState(device, index, state);
}

// Retail 0x16f0a8: stores the blend state of render target `index` in the device and marks it pending
// (the inlined D3DDevice_SetBlendState of the 6130 headers). Declared with two signatures in upstream's headers.
void rasterizer_set_packed_blend_state(D3DDevice *device, unsigned long index, blend_state_value state)
{
    set_blend_state(device, index, (unsigned long)state.value);
}
extern "C" void rasterizer_set_packed_blend_state(void *device, unsigned long index, unsigned long state)
{
    set_blend_state((D3DDevice *)device, index, state);
}

// Retail 0x5a2948: sets the device's five pending-state masks to all ones, so the next thread to own the device
// sends every state again (D3DTagCollection_SetAll on m_Pending).
extern "C" void rasterizer_device_prepare_thread_release(D3DDevice *device)
{
    D3DTagCollection_SetAll(&device->m_Pending);
}
