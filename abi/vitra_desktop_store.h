#pragma once
#include <stdint.h>

// Global to a Vitra settings root. One atomic transaction covers all screens.
// No HWND, capture permission, history, or variable-length data crosses here.
typedef struct VgPlacement {
    uint64_t id, screen;
    float x, y, width, height; // work-area relative DIPs
    uint32_t kind, style, locked, visible;
} VgPlacement;

typedef struct VgDesktopStore {
    uint64_t revision; // 0 means no desktop file yet
    uint32_t count, mode; // Coexist=1, Fusion=2, Immersive=3
    uint32_t fresh, safe; // out only. Safe mode disables takeover and writing.
    VgPlacement items[64];
} VgDesktopStore;

#ifdef __cplusplus
extern "C" {
#endif
typedef int32_t (__cdecl *VgDesktopCallback)(uint32_t write, VgDesktopStore* snapshot, uint32_t size);
void __cdecl vg_register_desktop_store(VgDesktopCallback cb);
#ifdef __cplusplus
}
#include <atomic>
static_assert(sizeof(VgPlacement) == 48 && sizeof(VgDesktopStore) == 3096);

namespace vitra::desktop_store {
inline std::atomic<VgDesktopCallback> callback{};

// 1 success, -1 revision conflict, 0 unavailable/unsafe. On failure the
// caller retains the old value. An unregistered native fixture cannot write.
inline int32_t load(VgDesktopStore& out)
{
    const auto fn = callback.load();
    return fn ? fn(0, &out, sizeof(out)) : 0;
}

inline int32_t commit(VgDesktopStore& draft)
{
    const auto fn = callback.load();
    return fn ? fn(1, &draft, sizeof(draft)) : 0;
}
} // namespace vitra::desktop_store
#endif
