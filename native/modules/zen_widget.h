// SPDX-License-Identifier: GPL-3.0-only
// From ZenDesktop ab5a07f, dev/widgets/desktop-core.wh.cpp (Lanbo, m417z).
// Source code is published under The GNU General Public License v3.0.
// Modified for Vitra on 2026-12-31: isolate ZcStoreCenter, ZcRender/fromPos,
// ZcHitCorner, ZcBeginCorner and ZcCornerMove from the overlay and settings.
// Pass work areas and pointer samples by value. No HWND or host is retained.
#pragma once
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <optional>

namespace vitra::zen {

struct PositionDip { long x, y; };

// Widget placement is relative to the monitor's work area, independent of
// virtual desktop origin, pixel density and taskbar placement.
inline PositionDip storeCenter(POINT center, RECT work, unsigned dpi)
{
    const double scale = (dpi ? dpi : 96) / 96.0;
    const LONG cx = std::min(std::max(center.x, work.left), work.right);
    const LONG cy = std::min(std::max(center.y, work.top), work.bottom);
    return {std::lround((cx - work.left) / scale), std::lround((cy - work.top) / scale)};
}

inline std::optional<POINT> restoreCenter(PositionDip position, RECT work, unsigned dpi)
{
    if (work.right <= work.left || work.bottom <= work.top) return {};
    const double scale = (dpi ? dpi : 96) / 96.0;
    const auto place = [scale](long dip, LONG start, LONG end) {
        // Preserve the upstream 20 px grab margin even after a monitor change.
        const double inset = std::min(20.0, (double(end) - start) / 2);
        return std::lround(std::clamp(start + dip * scale, start + inset, end - inset));
    };
    return POINT{place(position.x, work.left, work.right), place(position.y, work.top, work.bottom)};
}

enum class Corner { TopLeft, TopRight, BottomLeft, BottomRight };

inline std::optional<Corner> hitCorner(RECT rc, POINT screen)
{
    if (screen.x < rc.left || screen.x >= rc.right || screen.y < rc.top || screen.y >= rc.bottom)
        return {};
    constexpr LONG margin = 28;
    const bool left = screen.x < rc.left + margin;
    const bool right = screen.x >= rc.right - margin;
    const bool top = screen.y < rc.top + margin;
    const bool bottom = screen.y >= rc.bottom - margin;
    if (top && left) return Corner::TopLeft;
    if (top && right) return Corner::TopRight;
    if (bottom && left) return Corner::BottomLeft;
    if (bottom && right) return Corner::BottomRight;
    return {};
}

struct WidgetSize {
    POINT center;
    int percent;
};

// Anchoring the opposite corner keeps the widget stable as the pointer
// moves. Use the original drag sample on every frame to avoid rounding drift.
class CornerDrag {
public:
    CornerDrag(RECT widget, Corner corner, POINT cursor, int percent)
        : startPct(std::clamp(percent, 20, 800))
    {
        const bool left = corner == Corner::TopLeft || corner == Corner::BottomLeft;
        const bool top = corner == Corner::TopLeft || corner == Corner::TopRight;
        anchor = {left ? widget.right : widget.left, top ? widget.bottom : widget.top};
        width = (left ? -1.0 : 1.0) * (double(widget.right) - widget.left);
        height = (top ? -1.0 : 1.0) * (double(widget.bottom) - widget.top);
        startDist = std::max(8.0, distance(cursor));
    }

    WidgetSize move(POINT cursor) const
    {
        const auto pct = std::lround(std::clamp(startPct * distance(cursor) / startDist, 20.0, 800.0));
        const double ratio = double(pct) / startPct;
        return {{anchor.x + std::lround(width * ratio / 2),
                 anchor.y + std::lround(height * ratio / 2)}, static_cast<int>(pct)};
    }

private:
    double distance(POINT cursor) const
    {
        return std::hypot(double(cursor.x) - anchor.x, double(cursor.y) - anchor.y);
    }

    int startPct;
    POINT anchor;
    double width, height, startDist;
};

} // namespace vitra::zen
