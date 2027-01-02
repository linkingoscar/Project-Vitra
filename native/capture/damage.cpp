#include "vitra_damage.h"
#include <atomic>

namespace {
std::atomic<VgDamagePolicy> damagePolicy{};
}

extern "C" void __cdecl vg_register_damage(VgDamagePolicy policy)
{
    damagePolicy.store(policy);
}

extern "C" VgCopyPlan __cdecl vg_plan_damage(VgArea frame, VgArea storage, VgArea view, VgDamage changed)
{
    // Pure arithmetic on up to 16 rectangles. No controller round trip.
    const auto policy = damagePolicy.load();
    if (!policy || !changed.count || changed.count > VG_DAMAGE_LIMIT) return {};
    return policy(frame, storage, view, changed);
}
