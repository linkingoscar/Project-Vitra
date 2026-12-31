#pragma once
#include <stdint.h>

// In-process policy callback only. Each value is a nonzero session ID
// plus its promotion bit. No window, Explorer metadata or title crosses here.
#define VG_TRAY_PROMOTED UINT32_C(0x80000000)
#define VG_TRAY_LIMIT 64
enum VgTrayEdit { VG_TRAY_LAYOUT, VG_TRAY_TOGGLE, VG_TRAY_UP, VG_TRAY_DOWN };
typedef int32_t (__cdecl *VgTrayPolicy)(uint32_t* rows, uint32_t count, uint32_t id, uint32_t edit);

#ifdef __cplusplus
extern "C"
#endif
void __cdecl vg_register_tray_policy(VgTrayPolicy policy);
