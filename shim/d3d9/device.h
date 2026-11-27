// Xbox 360 build override of include/d3d9/device.h.
// The retail unit (tu/d3d9/query.cpp) is an inlined copy of D3DDevice_BeginConditionalSurvey from the XDK 6130
// d3d9.lib and writes that library's private device state. This build links the installed XDK's d3d9.lib, so the
// call goes through the public function instead.
#ifndef D3D9_DEVICE_H
#define D3D9_DEVICE_H
#include <xtl.h>
#include <stddef.h>
namespace D3D { class CDevice : public D3DDevice {}; }
inline unsigned long *d3d_device_issue_occlusion_query(D3D::CDevice *device, int index, int flag)
{
    D3DDevice_BeginConditionalSurvey(device, (DWORD)index, (DWORD)flag);
    return 0;
}
#endif
