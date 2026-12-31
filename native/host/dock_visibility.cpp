#include "host.h"

extern "C" uint32_t __cdecl vg_dock_activity(VgHost* host)
{
    if (!host || !host->dock) return VG_DOCK_BLOCKED;
    return host->dock->visibility.sample.load();
}

extern "C" int32_t __cdecl vg_dock_visibility_reply(VgHost* host, uint32_t sample, uint32_t retract)
{
    if (!host || !host->dock || retract > 1) return VG_INVALID;
    auto& state = host->dock->visibility;
    if (sample != state.sample.load()) return VG_EXPIRED;
    state.retractFor = retract ? sample : 0;
    return VG_OK;
}
