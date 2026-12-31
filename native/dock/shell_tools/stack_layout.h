#pragma once

#include "atrium/folder_stack_layout.h"

#include <optional>
#include <span>

namespace vitra::dock::stack {

// The DIP rectangles and clockwise tilt in radians are shared by painting
// and hit testing. Only the window and the input POINT are in screen px.
struct Page {
    atrium::StackPlacement placement;
    float scale{};
    size_t first{};
    size_t next() const { return first + placement.items.size(); }

    std::optional<size_t> hit(POINT screen) const
    {
        const RECT& w = placement.window;
        if (!PtInRect(&w, screen) || !(scale > 0)) return {};
        const float x = (screen.x - w.left) / scale, y = (screen.y - w.top) / scale;
        const auto inside = [](const D2D1_RECT_F& r, float u, float v) {
            return u >= r.left && u < r.right && v >= r.top && v < r.bottom;
        };
        for (size_t i = 0; i < placement.items.size(); ++i) {
            const auto& item = placement.items[i];
            if (inside(item.icon, x, y)) return first + i;
            const auto& r = item.label;
            const float cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
            const float c = std::cos(item.tilt), s = std::sin(item.tilt);
            if (inside(r, cx + c * (x - cx) + s * (y - cy), cy - s * (x - cx) + c * (y - cy)))
                return first + i;
        }
        return {};
    }
};

namespace detail {
inline bool fits(const atrium::StackPlacement& result, RECT work, float scale)
{
    const auto& w = result.window;
    if (result.items.empty() || w.left < work.left || w.right > work.right ||
        w.top < work.top || w.bottom > work.bottom || w.left >= w.right || w.top >= w.bottom) return false;
    // Atrium keeps one row even in a space smaller than that row. A clamped
    // fan can also have a label outside its window. Check the rotated bounds.
    const auto contained = [&](D2D1_RECT_F rect, float tilt) {
        const float cx = (rect.left + rect.right) / 2, cy = (rect.top + rect.bottom) / 2;
        const float rx = (rect.right - rect.left) / 2, ry = (rect.bottom - rect.top) / 2;
        const float c = std::abs(std::cos(tilt)), s = std::abs(std::sin(tilt));
        const float hx = c * rx + s * ry, hy = c * ry + s * rx;
        return cx - hx >= -0.001f && cy - hy >= -0.001f &&
               (cx + hx) * scale <= float(w.right - w.left) + 0.5f &&
               (cy + hy) * scale <= float(w.bottom - w.top) + 0.5f;
    };
    for (const auto& item : result.items)
        if (!contained(item.icon, 0) || !contained(item.label, item.tilt)) return false;
    return true;
}
} // namespace detail

// Measured widths are in DIP, indexed in the same order as the panel's
// immutable snapshot. Resume with next(). No placement means use the grid.
inline std::optional<Page> layout(RECT work, RECT bar, RECT anchor, atrium::BarEdge edge, UINT dpi,
                                  std::span<const float> widths, size_t first = 0, bool fan = true)
{
    const auto valid = [](RECT r) {
        return r.left < r.right && r.top < r.bottom && r.left >= -1000000 && r.top >= -1000000 &&
               r.right <= 1000000 && r.bottom <= 1000000;
    };
    if (first >= widths.size() || !valid(work) || !valid(bar) || !valid(anchor) ||
        dpi < 48 || dpi > 960) return {};
    const float scale = dpi / 96.f;
    const size_t remaining = widths.size() - first;
    if (fan && !atrium::Vertical(edge)) {
        const auto slice = widths.subspan(first, std::min<size_t>(8, remaining));
        if (std::all_of(slice.begin(), slice.end(), [](float v) { return std::isfinite(v) && v >= 0; })) {
            const std::vector<float> measured(slice.begin(), slice.end());
            auto result = atrium::FanPlacement(bar, anchor, work, scale, edge, measured);
            if (detail::fits(result, work, scale)) return Page{std::move(result), scale, first};
        }
    }
    auto column = atrium::ColumnPlacement(bar, anchor, work, scale, edge, remaining);
    if (!detail::fits(column, work, scale)) return {};
    return Page{std::move(column), scale, first};
}

} // namespace vitra::dock::stack
