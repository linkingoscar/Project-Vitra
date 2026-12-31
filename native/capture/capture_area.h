#pragma once

#include "lens.h"
#include "vitra_damage.h"
#include "atrium/panel_capture_bounds.h"

namespace vitra {
struct CaptureArea {
    RECT storage{}, view{};
};

// Atrium snaps the backdrop's padded origin down to 64 pixels and rounds
// the filter texture up. Allow for both roundings before intersecting the
// monitor. Keep the cache origin on that same grid to preserve mip sampling.
inline CaptureArea captureArea(const Geometry& g, SIZE extent)
{
    const RECT screen{0, 0, extent.cx, extent.cy};
    const std::vector<RECT> panels{surfaceBounds(g)};
    constexpr int pad = atrium::GlassRenderer::kPad;
    auto view = atrium::ComputeSecondaryCopyBounds(panels, screen, pad, 64);
    if (IsRectEmpty(&view) || !atrium::CopyBoundsCoverPanels(view, panels, screen, pad))
        return {screen, screen};
    view.left &= ~63L;
    view.top &= ~63L;
    view.right = std::min(screen.right, (view.right + 127L) & ~63L);
    view.bottom = std::min(screen.bottom, (view.bottom + 127L) & ~63L);
    if (!g.dock) return {screen, view};
    // On a static desktop WGC may not issue a new frame during a preview.
    // Keep one strip along the selected edge. Cover all alignments, the
    // largest body (36 + 64 DIP), margin (48 DIP) and shadow (18 DIP).
    const float dpi = std::max(g.workScale, g.scale);
    const auto reach = std::lround(100 * dpi) + std::lround(48 * dpi) + std::lround(18 * dpi) + pad + 64;
    RECT storage = screen;
    switch (g.dockEdge) {
    case 1:
        storage.bottom = std::max(view.bottom, std::min(extent.cy, (g.area.top + reach + 127L) & ~63L));
        break;
    case 2:
        storage.right = std::max(view.right, std::min(extent.cx, (g.area.left + reach + 127L) & ~63L));
        break;
    case 3:
        storage.left = std::min(view.left, std::max(0L, g.area.right - reach) & ~63L);
        break;
    default:
        storage.top = std::min(view.top, std::max(0L, g.area.bottom - reach) & ~63L);
        break;
    }
    return {storage, view};
}

inline VgArea asArea(RECT bounds)
{
    return {bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top};
}
} // namespace vitra
