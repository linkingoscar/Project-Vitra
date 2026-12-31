#pragma once
#include "vitra_glass.h"

/* One value-only, generation-tagged activity sample. No callbacks or HWNDs. */
#define VG_DOCK_FLOAT 0u
#define VG_DOCK_AUTO 1u
#define VG_DOCK_AVOID 2u
#define VG_DOCK_MODE 3u
#define VG_DOCK_NEAR 4u
#define VG_DOCK_MAXIMIZED 8u
#define VG_DOCK_BLOCKED 16u

#ifdef __cplusplus
extern "C" {
#endif
int32_t __cdecl vg_dock_visibility_init(VgHost *host, uint32_t mode);
uint32_t __cdecl vg_dock_activity(VgHost *host);
int32_t __cdecl vg_dock_visibility_reply(VgHost *host, uint32_t sample, uint32_t retract, uint32_t save_error);
#ifdef __cplusplus
}
#endif
