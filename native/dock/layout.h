#pragma once

#include "art.h"
#include "bar_edge.h"

#include <algorithm>
#include <cmath>
#include <optional>

namespace vitra::dock::layout {

// Units are DIPs until a window, anchor or tile is placed in physical pixels.
constexpr float padding = 16, pitch = 62, menuWidth = 60;
constexpr float ends = 2 * padding + menuWidth, margin = 12;
constexpr float body = 80, overlay = 154, baseline = 41;
constexpr float iconSize = 44, maxIconSize = 60;
constexpr float iconBottom = body - baseline + iconSize / 2;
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
    result.slots = int(std::clamp(capacity, 1.f, float(motion::HoverRow::capacity)));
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

// Always sample the wave on the resting grid so icons never chase the mouse.
inline float centerX(int index, int count, int width, float dpi)
{
    return index == count ? width - menuInset * dpi : (padding + pitch * (index + .5f)) * dpi;
}

inline int hit(POINT client, const Art& art, float dpi)
{
    const int count = int(art.tiles.size());
    if (!std::isfinite(dpi) || dpi <= 0) return -1;
    const float x = client.x / dpi, y = client.y / dpi;
    if (x < 10 || x > ends + pitch * count - 10 || y < 0 || y >= body - 2) return -1;
    if (art.row.tiles().size() == art.tiles.size()) {
        if (const int i = art.row.hit(x, y); i >= 0) return i;
    }
    // Preserve the larger button targets in the gaps, on running markers,
    // and while collapsing the wave for drag and drop.
    return std::clamp(int((x - padding) / pitch), 0, count);
}

inline POINT menuAnchor(RECT panel, int index, const Art& art, float dpi)
{
    const auto tile = tileRect(index, panel.right - panel.left, panel.bottom - panel.top, dpi, art);
    return {panel.left + (tile.left + tile.right) / 2, panel.top - std::lround(padding * dpi)};
}

// A tap can finish before the next frame. Give it an immediate two-percent
// inset and let the same spring finish pressing or rebound on release.
inline void setPressed(Art& art, int index, bool reduced)
{
    if (index >= 0) {
        if (reduced) art.pressDepth = {1, 0};
        else if (art.released != index || art.pressDepth.value < .25f) art.pressDepth = {.25f, 0};
        art.released = -1;
        // The immediate press paint can be followed by a release and a long
        // frame before trackPixels runs. Always replace that transient paint.
        art.previous.count = -1;
    } else {
        art.released = !reduced && art.pressed == art.hovered ? art.pressed : -1;
        if (art.released < 0) art.pressDepth = {};
    }
    art.pressed = index;
}

// The two Lume springs can reverse in flight. Stop at physical limits so
// overshoot never expands a tile outside its unpressed bounds.
inline bool stepSpring(lume::platform::windows::DockSpring& spring, float goal, float dt,
                       float omega, float zeta, bool snap)
{
    if (spring.value == goal && spring.velocity == 0) return false;
    spring.Step(goal, dt, omega, zeta, .004f, snap);
    if (spring.value < 0 || spring.value > 1) spring = {std::clamp(spring.value, 0.f, 1.f), 0};
    return spring.value != goal || spring.velocity != 0;
}

// Snap places a fresh page immediately. Reduced motion also suppresses
// magnification, but keeps hover text, keyboard focus and a static press inset.
inline bool advance(Art& art, float dpi, std::optional<double> pointerX, double elapsedMs,
                    bool reduced, bool snap = false)
{
    const auto count = int(art.tiles.size());
    const int hot = reduced ? -1 : (art.hovered >= 0 ? art.hovered : art.focused);
    const bool dragging = art.pressed >= 0 && art.pressed != art.hovered;
    const bool immediate = snap || reduced;
    constexpr motion::Grid grid{padding + pitch / 2, iconBottom, iconSize, pitch,
                                double(maxIconSize) / iconSize, motion::Curve::MacDock, true};
    std::optional<double> focus;
    if (hot >= 0 && hot < count) {
        focus = grid.firstCenter + grid.pitch * hot;
        if (art.hovered >= 0 && pointerX && std::isfinite(*pointerX) && dpi > 0)
            focus = std::clamp(*pointerX / dpi, grid.firstCenter, grid.firstCenter + grid.pitch * (count - 1));
    }
    const double ms = std::isfinite(elapsedMs) ? std::clamp(elapsedMs, 0., 100.) : 0;
    const bool moving = art.row.advance(grid, art.tiles.size(), focus, ms / 1000., immediate, dragging);
    using namespace lume::platform::windows;
    const float dt = float(ms / 1000.);
    const bool menu = stepSpring(art.menuZoom, !dragging && hot == count ? 1.f : 0.f, dt,
                                 MagnifyOmega, MagnifyZeta, immediate || dragging);
    const bool down = art.pressed >= 0;
    const bool pressing = stepSpring(art.pressDepth, down ? 1.f : 0.f, dt,
                                    SlideOmega * (down ? 2.5f : 1.5f), SlideZeta, immediate || dragging);
    if (!down && !pressing) art.released = -1;
    art.trackPixels(dpi);
    return moving || menu || pressing;
}

} // namespace vitra::dock::layout
