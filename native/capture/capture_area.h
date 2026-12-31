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
    // Any Dock page or pin count can be exposed on a static desktop. Keep
    // those columns current. A freely movable lens may need any source pixel.
    return {g.dock ? RECT{0, view.top, extent.cx, view.bottom} : screen, view};
}

inline VgArea asArea(RECT bounds)
{
    return {bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top};
}
} // namespace vitra
