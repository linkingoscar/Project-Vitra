#include "vitra_glass.h"

#include <stddef.h>

#ifdef __cplusplus
#define VG_ASSERT static_assert
#define VG_ALIGNOF alignof
#else
#define VG_ASSERT _Static_assert
#define VG_ALIGNOF _Alignof
#endif

#define CHECK_OFFSET(type, field, offset) \
    VG_ASSERT(offsetof(type, field) == (offset), #type "." #field " offset")

VG_ASSERT(VG_ABI_VERSION == 0x00010000u, "ABI version");

VG_ASSERT(sizeof(VgCmd) == 72, "VgCmd size");
VG_ASSERT(VG_ALIGNOF(VgCmd) == 8, "VgCmd alignment");
CHECK_OFFSET(VgCmd, size, 0);
CHECK_OFFSET(VgCmd, op, 4);
CHECK_OFFSET(VgCmd, seq, 8);
CHECK_OFFSET(VgCmd, epoch, 16);
CHECK_OFFSET(VgCmd, flags, 24);
CHECK_OFFSET(VgCmd, preset, 28);
CHECK_OFFSET(VgCmd, transparency, 32);
CHECK_OFFSET(VgCmd, blur, 36);
CHECK_OFFSET(VgCmd, refraction, 40);
CHECK_OFFSET(VgCmd, highlight, 44);
CHECK_OFFSET(VgCmd, dispersion, 48);
CHECK_OFFSET(VgCmd, radius, 52);
CHECK_OFFSET(VgCmd, edge, 56);
CHECK_OFFSET(VgCmd, shadow, 60);
CHECK_OFFSET(VgCmd, tint_rgb, 64);
CHECK_OFFSET(VgCmd, reserved, 68);

VG_ASSERT(sizeof(VgEvent) == 40, "VgEvent size");
VG_ASSERT(VG_ALIGNOF(VgEvent) == 8, "VgEvent alignment");
CHECK_OFFSET(VgEvent, size, 0);
CHECK_OFFSET(VgEvent, kind, 4);
CHECK_OFFSET(VgEvent, seq, 8);
CHECK_OFFSET(VgEvent, epoch, 16);
CHECK_OFFSET(VgEvent, hr, 24);
CHECK_OFFSET(VgEvent, state, 28);
CHECK_OFFSET(VgEvent, blockers, 32);
CHECK_OFFSET(VgEvent, reason, 36);
