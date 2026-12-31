#pragma once
#include <stdint.h>

// Coordinates are integer pixels, widths/heights are positive. No pointer or
// capture resource can be retained by this value-only, stateless policy.
#define VG_DAMAGE_LIMIT 16
typedef struct VgArea {
    int32_t x, y, width, height;
} VgArea;

typedef struct VgDamage {
    uint32_t count;
    VgArea areas[VG_DAMAGE_LIMIT];
} VgDamage;

typedef struct VgCopyPlan {
    uint32_t valid, redraw;
    VgDamage local;
} VgCopyPlan;

typedef VgCopyPlan (__cdecl *VgDamagePolicy)(VgArea frame, VgArea storage, VgArea view, VgDamage changed);

#ifdef __cplusplus
extern "C" {
#endif
void __cdecl vg_register_damage(VgDamagePolicy policy);
VgCopyPlan __cdecl vg_plan_damage(VgArea frame, VgArea storage, VgArea view, VgDamage changed);
#ifdef __cplusplus
}
static_assert(sizeof(VgArea) == 16 && sizeof(VgDamage) == 260 && sizeof(VgCopyPlan) == 268);
#endif
