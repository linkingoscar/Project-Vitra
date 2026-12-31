#pragma once
#include <stdint.h>

// Fixed stores only. No paths or application identifiers cross this boundary.
// Snapshots are immutable for the duration of the synchronous callback.
#define VG_LAUNCHER 1u
#define VG_DISPLAYS 2u
#define VG_ICONS 3u
#define VG_DISPLAY_LINKS 4u
#define VG_LAYOUT 5u
#ifdef __cplusplus
extern "C" {
#endif
typedef int32_t (__cdecl *VgReplacePreferences)(uint32_t kind, const uint8_t* before, uint32_t before_len,
                                              const uint8_t* after, uint32_t after_len);
void __cdecl vg_register_preferences(VgReplacePreferences callback);
#ifdef __cplusplus
}
#include <span>
namespace vitra::preferences {
// Empty before requires absence. Only the display store permits deletion.
bool replace(uint32_t kind, std::span<const uint8_t> before, std::span<const uint8_t> after);
}
#endif
