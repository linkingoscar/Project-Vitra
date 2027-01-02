#pragma once

#include "vitra_damage.h"

namespace vitra {
// The initial frame and the first arrival after a one-second interval refresh
// the entire storage area. Never poll or redraw solely to refresh a static view.
inline VgCopyPlan framePlan(bool seeded, unsigned long long elapsedMs, VgArea frame,
                            VgArea storage, VgArea view, const VgDamage& changed)
{
    if (!seeded || elapsedMs >= 1000) return {};
    return vg_plan_damage(frame, storage, view, changed);
}

inline bool singleReport(bool enabled, unsigned arrivals)
{
    return enabled && arrivals == 1;
}
} // namespace vitra
