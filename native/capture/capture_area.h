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
    // Cover every horizontal alignment, the tallest body (36 + 64 DIP),
    // largest bottom gap (48 DIP), and the lens shadow (18 DIP).
    const float dpi = std::max(g.workScale, g.scale);
    const auto reach = std::lround(100 * dpi) + std::lround(48 * dpi) + std::lround(18 * dpi);
    const auto top = std::max(0L, g.area.bottom - reach - pad - 64) & ~63L;
    return {RECT{0, std::min(top, view.top), extent.cx, extent.cy}, view};
}

inline VgArea asArea(RECT bounds)
{
    return {bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top};
}
} // namespace vitra
