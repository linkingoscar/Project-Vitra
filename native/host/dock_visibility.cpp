#include "host.h"

extern "C" int32_t __cdecl vg_dock_visibility_init(VgHost* host, uint32_t mode)
{
    if (!host || !host->dock || mode > VG_DOCK_AVOID) return VG_INVALID;
    host->dock->visibility.select(mode);
    return VG_OK;
}

extern "C" uint32_t __cdecl vg_dock_activity(VgHost* host)
{
    if (!host || !host->dock) return VG_DOCK_BLOCKED;
    return host->dock->visibility.sample.load();
}

extern "C" int32_t __cdecl vg_dock_visibility_reply(VgHost* host, uint32_t sample, uint32_t retract,
                                                     uint32_t saveError)
{
    if (!host || !host->dock || retract > 1 || saveError > 1) return VG_INVALID;
    auto& state = host->dock->visibility;
    if (saveError) state.saveFailed = true;
    if (sample != state.sample.load()) return VG_EXPIRED;
    state.retractFor = retract ? sample : 0;
    return VG_OK;
}
