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

VG_ASSERT(VG_ABI_VERSION == 0x00030000u, "ABI version");
VG_ASSERT(sizeof(VgDockStyle) == 36, "VgDockStyle size");
CHECK_OFFSET(VgDockStyle, theme, 24);
CHECK_OFFSET(VgDockStyle, edge, 28);
CHECK_OFFSET(VgDockStyle, window_behavior, 32);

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

VG_ASSERT(VG_DOCK_VERSION == 0x00030000u, "Dock ABI version");
VG_ASSERT(sizeof(VgDockPin) == 10640, "VgDockPin size");
VG_ASSERT(VG_ALIGNOF(VgDockPin) == 8, "VgDockPin alignment");
CHECK_OFFSET(VgDockPin, app, 0);
CHECK_OFFSET(VgDockPin, label, 8);
CHECK_OFFSET(VgDockPin, source, 136);
CHECK_OFFSET(VgDockPin, target, 2184);
CHECK_OFFSET(VgDockPin, args, 4232);
CHECK_OFFSET(VgDockPin, workdir, 8328);
CHECK_OFFSET(VgDockPin, model, 10376);

VG_ASSERT(sizeof(VgDockWindow) == 152, "VgDockWindow size");
VG_ASSERT(VG_ALIGNOF(VgDockWindow) == 8, "VgDockWindow alignment");
CHECK_OFFSET(VgDockWindow, app, 0);
CHECK_OFFSET(VgDockWindow, token, 8);
CHECK_OFFSET(VgDockWindow, active, 16);
CHECK_OFFSET(VgDockWindow, reserved, 20);
CHECK_OFFSET(VgDockWindow, label, 24);

VG_ASSERT(sizeof(VgDockInventory) == 19480, "VgDockInventory size");
VG_ASSERT(VG_ALIGNOF(VgDockInventory) == 8, "VgDockInventory alignment");
CHECK_OFFSET(VgDockInventory, size, 0);
CHECK_OFFSET(VgDockInventory, version, 4);
CHECK_OFFSET(VgDockInventory, count, 8);
CHECK_OFFSET(VgDockInventory, reserved, 12);
CHECK_OFFSET(VgDockInventory, revision, 16);
CHECK_OFFSET(VgDockInventory, windows, 24);

VG_ASSERT(sizeof(VgDockItem) == 152, "VgDockItem size");
VG_ASSERT(VG_ALIGNOF(VgDockItem) == 8, "VgDockItem alignment");
CHECK_OFFSET(VgDockItem, app, 0);
CHECK_OFFSET(VgDockItem, flags, 8);
CHECK_OFFSET(VgDockItem, count, 12);
CHECK_OFFSET(VgDockItem, label, 16);
CHECK_OFFSET(VgDockItem, cycle_token, 144);

VG_ASSERT(sizeof(VgDockScene) == 6104, "VgDockScene size");
VG_ASSERT(VG_ALIGNOF(VgDockScene) == 8, "VgDockScene alignment");
CHECK_OFFSET(VgDockScene, size, 0);
CHECK_OFFSET(VgDockScene, version, 4);
CHECK_OFFSET(VgDockScene, count, 8);
CHECK_OFFSET(VgDockScene, reserved, 12);
CHECK_OFFSET(VgDockScene, revision, 16);
CHECK_OFFSET(VgDockScene, items, 24);
