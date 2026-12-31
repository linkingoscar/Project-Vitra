// SPDX-License-Identifier: AGPL-3.0-only
// fitBox adapts MacDock e625164c src/windowing/picker/layout.rs (MIT).
// Copyright (c) 2026 Jayson Christopher Lim. See third-party/licenses/MacDock.txt.
// Visible adapts Seelen UI 63c14f89 src/ui/svelte/weg-preview/livePreview.ts
// (AGPL-3.0, eythaann and contributors). No image or webview dependency.
#pragma once

#include "lume_dock.h"
#include <array>
#include <cmath>
#include <cstdint>

namespace vitra::dock::preview {

constexpr int capacity = 4;

// The cursor addresses the full snapshot. Only the slice [first, first+count)
// owns screen rectangles and potentially live thumbnails.
struct Cursor {
    size_t total{}, slots{1}, index{};
    bool reselect{};

    size_t first() const { return index / slots * slots; }
    int count() const { return int(std::min(slots, total - first())); }
    int focused() const { return int(index - first()); }
    bool before() const { return first() != 0; }
    bool after() const { return total - first() > slots; }

    bool move(WPARAM key)
    {
        if (!total) return false;
        const auto previous = index;
        switch (key) {
        case VK_HOME: index = 0; break;
        case VK_END: index = total - 1; break;
        case VK_LEFT: case VK_UP: if (index) --index; break;
        case VK_RIGHT: case VK_DOWN: if (index + 1 < total) ++index; break;
        case VK_PRIOR: if (before()) index -= slots; break;
        case VK_NEXT: if (after()) index = std::min(index + slots, total - 1); break;
        default: return false;
        }
        // A handled boundary key is not a choice of the new occupant.
        if (index != previous) reselect = false;
        return true;
    }
};

// A pending asynchronous click belongs to exactly one opening. Legacy
// callers use session zero. Posting a token never authorizes activation.
struct Selection {
    WPARAM token{};
    LPARAM session{};
    double until{};

    bool pending(double now) const { return token && now < until; }
    bool consume(WPARAM id, LPARAM opening, double now)
    {
        if (!pending(now) || id != token || opening != session) return false;
        token = 0;
        return true;
    }
};

struct Visible {
    std::array<HWND, capacity> seen{};
    size_t used{};

    RECT take(HWND id, RECT box, RECT viewport, RECT clip)
    {
        RECT rect{};
        if (!id || used == seen.size() || !IntersectRect(&rect, &box, &viewport) ||
            !IntersectRect(&rect, &rect, &clip) ||
            std::find(seen.begin(), seen.begin() + used, id) != seen.begin() + used) return {};
        seen[used++] = id;
        return rect;
    }
};

// MacDock fit_box. Never enlarge small sources. The caller falls back to
// text on invalid source sizes, so no empty crop reaches DWM.
inline RECT fitBox(RECT box, RECT crop)
{
    if (IsRectEmpty(&box) || IsRectEmpty(&crop)) return {};
    const LONG width = box.right - box.left, height = box.bottom - box.top;
    const LONG cx = crop.right - crop.left, cy = crop.bottom - crop.top;
    const double scale = std::min({double(width) / cx, double(height) / cy, 1.});
    const LONG w = std::max(1L, std::lround(cx * scale)), h = std::max(1L, std::lround(cy * scale));
    const LONG x = box.left + (width - w + 1) / 2, y = box.top + (height - h + 1) / 2;
    return {x, y, x + w, y + h};
}

struct Layout {
    RECT area{}, viewport{}, back{}, next{}, counter{};
    LONG pad{}, label{}, width{}, height{};
    size_t slots{};
    bool side{};

    RECT card(int slot, int count) const
    {
        const LONG along = (side ? height : width) + pad;
        const LONG start = pad + slot * along + (LONG(slots) - count) * along / 2;
        const LONG x = side ? pad : start, y = side ? start : pad;
        return {x, y, x + width, y + height};
    }
};

// All coordinates are physical pixels. Keep the footer and panel stationary
// across pages, centering a short last row. Narrow work areas reduce slots.
inline Layout arrange(RECT work, RECT panel, RECT tile, lume_dock::Edge edge, float dpi, size_t total)
{
    Layout out;
    if (!total || !std::isfinite(dpi) || dpi <= 0 || dpi > 8) return {};
    const auto px = [dpi](int dip) { return std::max(1L, std::lround(dip * dpi)); };
    const LONG pad = out.pad = std::max(3L, px(8)), label = out.label = px(24);
    const auto space = lume_dock::SpaceInsideDock(work, panel, edge, pad);
    const LONG spanX = space.right - space.left, spanY = space.bottom - space.top;
    const bool side = out.side = edge == lume_dock::Edge::Left || edge == lume_dock::Edge::Right;
    for (LONG n = LONG(std::min<size_t>(total, capacity)); n; --n) {
        const LONG footer = size_t(n) < total ? label + pad : 0;
        const LONG width = std::min(px(208), (spanX - pad) / (side ? 1 : n) - pad);
        const LONG height = std::min(px(112) + label + 2 * pad, (spanY - pad - footer) / (side ? n : 1) - pad);
        if (width < std::max(px(104), 4 * pad) || height < px(56) + label + 2 * pad) continue;
        const LONG w = pad + (side ? 1 : n) * (width + pad);
        const LONG h = pad + (side ? n : 1) * (height + pad) + footer;
        const auto origin = lume_dock::DockPopupOrigin(space, tile, edge, w, h);
        out.area = {origin.x, origin.y, origin.x + w, origin.y + h};
        out.viewport = {0, 0, w, h - footer};
        if (footer) {
            out.back = {pad, h - footer, pad + label, h - pad};
            out.next = {w - pad - label, h - footer, w - pad, h - pad};
            out.counter = {out.back.right, h - footer, out.next.left, h - pad};
        }
        out.slots = n;
        out.width = width;
        out.height = height;
        return out;
    }
    return {};
}

} // namespace vitra::dock::preview
