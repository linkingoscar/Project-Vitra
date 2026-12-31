#pragma once

#include "bar_edge.h"
#include "motion.h"

#include <algorithm>
#include <cmath>
#include <span>

namespace vitra::dock::layout {

// Units are DIPs until a window, anchor or tile is placed in physical pixels.
constexpr float padding = 16, pitch = 62, menuWidth = 60;
constexpr float ends = 2 * padding + menuWidth, margin = 12;
constexpr float body = 80, overlay = 154, baseline = 41;
constexpr float menuInset = 40, dividerInset = menuInset + menuWidth / 2;

struct Placement {
    RECT panel{};
    float dpi{1};
    int slots{1}, start{}, count{};
};

inline int pageStart(int start, int slots, int total, int direction)
{
    if (total <= 0 || slots <= 0) return 0;
    const int first = std::clamp(start, 0, total - 1) / slots * slots;
    if (direction < 0 && first > 0) return first - slots;
    if (direction > 0 && total - first > slots) return first + slots;
    return first;
}

inline LONG overlayHeight(float dpi)
{
    return std::max(1L, std::lround(overlay * dpi));
}

inline Placement place(RECT work, float scale, int total, int start)
{
    if (total <= 0 || work.right <= work.left || work.bottom <= work.top) return {};
    const atrium::EdgeFrame frame(atrium::BarEdge::Bottom, work);
    if (frame.Along() <= 0 || frame.Across() <= 0) return {};
    Placement result;
    // Even on a narrow desktop, leave room for one application and the menu.
    if (!std::isfinite(scale) || scale <= 0) scale = 1;
    result.dpi = std::min({scale, frame.Along() / (ends + pitch), frame.Across() / (overlay + margin)});
    const float capacity = (frame.Along() / result.dpi - ends - 2 * margin) / pitch;
    result.slots = int(std::clamp(capacity, 1.f, 40.f));
    result.start = pageStart(start, result.slots, total, 0);
    result.count = std::min(result.slots, total - result.start);

    // The host already supplies the usable area in monitor-relative pixels.
    // Never restore a taskbar reservation or claim space along the edge.
    atrium::BarPlacement p;
    p.edge = frame.edge;
    p.monitor = p.work = work;
    p.anchorToMonitor = false;
    p.ownReserve = 0;
    p.winW = std::max(1L, std::lround((ends + pitch * result.count) * result.dpi));
    p.winH = p.barH = std::max(1L, std::lround(body * result.dpi));
    p.margin = std::lround(margin * result.dpi);
    result.panel = atrium::PlaceBarWindow(p);
    return result;
}

// Hit targets and menu anchors stay on the resting grid while icons animate.
inline float centerX(int index, int count, int width, float dpi)
{
    return index == count ? width - menuInset * dpi : (padding + pitch * (index + .5f)) * dpi;
}

inline int hit(POINT client, int count, float dpi)
{
    if (count < 0 || !std::isfinite(dpi) || dpi <= 0) return -1;
    const float x = client.x / dpi, y = client.y / dpi;
    if (x < 10 || x > ends + pitch * count - 10 || y < 0 || y >= body - 2) return -1;
    return std::clamp(int((x - padding) / pitch), 0, count);
}

inline POINT menuAnchor(RECT panel, int index, int count, float dpi)
{
    const float x = centerX(index, count, panel.right - panel.left, dpi);
    return {panel.left + std::lround(x), panel.top - std::lround(padding * dpi)};
}

// Return true only while another frame is needed. A forced or system-wide
// reduction in motion settles all values immediately, including neighbours.
inline bool advance(std::span<float> emphasis, int hot, double elapsedMs, bool reduced)
{
    if (hot >= int(emphasis.size())) hot = -1;
    bool moving = false;
    for (int i = 0; i < int(emphasis.size()); ++i) {
        const float goal = hot < 0 ? 0.f : i == hot ? 1.f : std::abs(i - hot) == 1 ? .22f : 0.f;
        auto& value = emphasis[i];
        if (reduced) value = goal;
        else {
            value = atrium::motion::Approach(value, goal, std::max(0., elapsedMs), 1000.f / 48.f);
            if (std::abs(value - goal) < .01f) value = goal;
            else moving = true;
        }
    }
    return moving;
}

} // namespace vitra::dock::layout
