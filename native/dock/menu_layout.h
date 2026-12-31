#pragma once

#include <windows.h>
#include "lume_dock.h"
#include "atrium/taskbar_volume_gesture.h"
#include "ui/list_scroll.h"

#include <algorithm>
#include <cmath>

namespace vitra::dock::menu_layout {

struct Box {
    RECT bounds{};
    int pad{}, line{}, shown{};
};

// Use physical pixels for both the viewport and pointer hit tests. A short
// work area may fit fewer than ten rows, even at the same nominal DPI.
inline Box place(RECT work, int x, int bottom, float dpi, int count)
{
    if (IsRectEmpty(&work) || count <= 0) return {};
    if (!std::isfinite(dpi) || dpi <= 0) dpi = 1;
    const int width = std::clamp<int>(std::lround(304 * dpi), 1, work.right - work.left);
    bottom = std::clamp<int>(bottom, work.top, work.bottom);
    const int above = bottom - work.top, below = work.bottom - bottom;
    // A taskbar at the top or side may leave more space below its icon.
    const bool flip = above < below && above < std::lround((16 + std::min(10, count) * 36) * dpi);
    // Dock and tray callers supply the desired boundary point. A centred
    // two-pixel anchor on the opposite side keeps that boundary gap-free.
    const auto edge = flip ? lume_dock::Edge::Top : lume_dock::Edge::Bottom;
    const LONG y = flip ? bottom - 1 : bottom;
    const RECT anchor{x - 1, y, x + 1, y + 1};
    const auto space = lume_dock::SpaceInsideDock(work, anchor, edge, 0);
    const int room = space.bottom - space.top;
    if (room < 1) return {};
    const int pad = std::min<int>(std::lround(8 * dpi), (std::min(width, room) - 1) / 2);
    const int line = std::clamp<int>(std::lround(36 * dpi), 1, room - 2 * pad);
    const int shown = std::min({10, count, (room - 2 * pad) / line});
    const int height = shown * line + 2 * pad;
    const auto at = lume_dock::DockPopupOrigin(space, anchor, edge, width, height);
    return {{at.x, at.y, at.x + width, at.y + height}, pad, line, shown};
}

struct List {
    atrium::ListScroll scroll;
    atrium::TaskbarVolumeWheel motion;
    int current{}, count{}, line{}, shown{};

    void reset(int rows, const Box& box)
    {
        count = rows;
        line = box.line;
        shown = box.shown;
        current = 0;
        motion.Reset();
        scroll.Reset();
        scroll.Fit(float(rows * line), float(shown * line));
    }

    int offset() const { return int(std::lround(scroll.Offset())); }
    int hit(int y) const { return y < 0 || y >= shown * line ? -1 : (y + offset()) / line; }

    void reveal() { scroll.Reveal(float(current * line), float((current + 1) * line)); }

    void select(int index)
    {
        motion.Reset();
        current = (index + count) % count;
        reveal();
    }

    // Accumulate precision touchpad deltas before changing the selected row.
    // Only glide if the new selection is already visible. Page jumps and
    // reduced motion always land on complete rows immediately.
    bool wheel(int delta, UINT lines, double now, bool reduced)
    {
        const int turns = motion.Add(L"menu", delta);
        if (!turns || !lines) return scroll.Step(now);
        const int step = lines == WHEEL_PAGESCROLL ? shown : int(std::min(lines, UINT(shown)));
        const int change = -turns * (shown == count ? 1 : step);
        current = std::clamp(current + change, 0, count - 1);
        scroll.Step(now);
        scroll.Wheel(-change * WHEEL_DELTA, float(line), now);
        if (reduced || current * line < offset() || (current + 1) * line > offset() + shown * line)
            reveal();
        return scroll.Step(now);
    }
};

} // namespace vitra::dock::menu_layout
