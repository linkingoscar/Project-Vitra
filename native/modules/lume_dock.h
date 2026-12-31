// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Lume 作者
// From Lumedesktop 1883ecf, native-rebuild/platform/windows/dock/
// dock_popup_bounds.h and dock_summon_edge.h.
// Modified for Vitra on 2026-12-31: accept only monitor rectangles, edge
// and pointer data. No display discovery, taskbar changes or input hooks.
#pragma once
#include <windows.h>
#include <algorithm>
#include <cstddef>
#include <optional>
#include <span>

namespace vitra::lume_dock {

enum class Edge { Top, Bottom, Left, Right };
struct Screen { RECT bounds, work; };

// All coordinates are physical desktop pixels. A collapsed rectangle
// indicates there is no room on the requested side of the anchor.
inline RECT SpaceInsideDock(RECT work, const RECT& anchor, Edge edge, LONG gap)
{
    if (IsRectEmpty(&anchor) || IsRectEmpty(&work)) return work;
    gap = std::max(0L, gap);
    switch (edge) {
    case Edge::Top: work.top = std::clamp(anchor.bottom + gap, work.top, work.bottom); break;
    case Edge::Left: work.left = std::clamp(anchor.right + gap, work.left, work.right); break;
    case Edge::Right: work.right = std::clamp(anchor.left - gap, work.left, work.right); break;
    case Edge::Bottom: work.bottom = std::clamp(anchor.top - gap, work.top, work.bottom); break;
    }
    return work;
}

// The caller constrains the popup dimensions to the available space first.
inline POINT DockPopupOrigin(const RECT& space, const RECT& anchor, Edge edge, LONG width, LONG height)
{
    const LONG centerX = anchor.left + (anchor.right - anchor.left - width) / 2;
    const LONG centerY = anchor.top + (anchor.bottom - anchor.top - height) / 2;
    const LONG x = edge == Edge::Left ? space.left : edge == Edge::Right ? space.right - width : centerX;
    const LONG y = edge == Edge::Top ? space.top : edge == Edge::Bottom ? space.bottom - height : centerY;
    return {std::clamp(x, space.left, std::max(space.left, space.right - width)),
            std::clamp(y, space.top, std::max(space.top, space.bottom - height))};
}

class DockSummonEdge {
public:
    static bool Occupied(const Screen& screen, Edge edge)
    {
        if (IsRectEmpty(&screen.work)) return false;
        switch (edge) {
        case Edge::Bottom: return screen.work.bottom < screen.bounds.bottom;
        case Edge::Top: return screen.work.top > screen.bounds.top;
        case Edge::Left: return screen.work.left > screen.bounds.left;
        case Edge::Right: return screen.work.right < screen.bounds.right;
        }
        return false;
    }

    static bool AtEdge(POINT point, const Screen& screen, Edge edge)
    {
        // Never consume hits inside a strip reserved by another application.
        const auto& bounds = IsRectEmpty(&screen.work) ? screen.bounds : screen.work;
        const LONG depth = Occupied(screen, edge) ? 4 : 1;
        if (!PtInRect(&screen.bounds, point) || !PtInRect(&bounds, point)) return false;
        switch (edge) {
        case Edge::Bottom: return bounds.bottom - point.y <= depth;
        case Edge::Top: return point.y - bounds.top < depth;
        case Edge::Left: return point.x - bounds.left < depth;
        case Edge::Right: return bounds.right - point.x <= depth;
        }
        return false;
    }

    void Reset(std::optional<POINT> point, std::span<const Screen> screens, Edge edge)
    {
        touching_ = !point || Target(*point, screens, edge).has_value();
    }

    std::optional<std::size_t> Move(POINT point, std::span<const Screen> screens, Edge edge)
    {
        const auto target = Target(point, screens, edge);
        const bool entered = target.has_value() && !touching_;
        touching_ = target.has_value();
        return entered ? target : std::nullopt;
    }

private:
    static std::optional<std::size_t> Target(POINT point, std::span<const Screen> screens, Edge edge)
    {
        for (std::size_t slot = 0; slot < screens.size(); ++slot)
            if (AtEdge(point, screens[slot], edge)) return slot;
        return std::nullopt;
    }

    bool touching_ = true;
};

} // namespace vitra::lume_dock
