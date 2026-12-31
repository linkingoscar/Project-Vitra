#pragma once

#include "art.h"
#include "bar_edge.h"
#include "lume_dock.h"

#include <algorithm>
#include <cmath>
#include <optional>

namespace vitra::dock::layout {

// Units are DIPs until a window, anchor or tile is placed in physical pixels.
constexpr float padding = 16, menuWidth = 60;
constexpr float ends = 2 * padding + menuWidth, sideInset = 12;
constexpr float pitch = DockMetrics{}.pitch(), iconSize = DockMetrics{}.icon, maxIconSize = DockMetrics{}.peak();
constexpr float menuInset = 40, dividerInset = menuInset + menuWidth / 2;

// EnumDisplaySettings returns 0 or 1 for an unspecified default refresh.
constexpr double framePeriod(unsigned hz) { return hz < 24 || hz > 1000 ? 1. / 60. : 1. / hz; }

constexpr atrium::BarEdge barEdge(unsigned edge)
{
    return edge <= 3 ? static_cast<atrium::BarEdge>(edge) : atrium::BarEdge::Bottom;
}

constexpr bool vertical(unsigned edge) { return atrium::Vertical(barEdge(edge)); }

constexpr lume_dock::Edge popupEdge(unsigned edge)
{
    switch (barEdge(edge)) {
    case atrium::BarEdge::Top: return lume_dock::Edge::Top;
    case atrium::BarEdge::Left: return lume_dock::Edge::Left;
    case atrium::BarEdge::Right: return lume_dock::Edge::Right;
    default: return lume_dock::Edge::Bottom;
    }
}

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

inline LONG overlayHeight(float dpi, const DockMetrics& m = {})
{
    return std::max(1L, std::lround(m.overlay() * dpi));
}

inline RECT overlayRect(RECT panel, float dpi, const DockMetrics& m)
{
    const atrium::EdgeFrame frame(barEdge(m.edge), panel);
    const LONG outer = LONG(frame.Across());
    return frame.ToArea(RECT{0, outer - overlayHeight(dpi, m), LONG(frame.Along()), outer});
}

// MacDock e625164 src/dock/layout.rs (MIT), Copyright (c) 2026 Jayson
// Christopher Lim. Adapt the size, zoom and edge inset to Vitra's paged row.
inline Placement place(RECT work, float scale, int total, int start, const DockMetrics& m = {})
{
    // Zero applications still leaves the recovery menu, including its hit area.
    if (total < 0 || work.right <= work.left || work.bottom <= work.top) return {};
    const atrium::EdgeFrame frame(barEdge(m.edge), work);
    if (frame.Along() <= 0 || frame.Across() <= 0) return {};
    Placement result;
    // Even on a narrow desktop, leave room for one application and the menu.
    if (!std::isfinite(scale) || scale <= 0) scale = 1;
    result.dpi = std::min({scale, frame.Along() / (ends + m.pitch()), frame.Across() / (m.overlay() + m.bottomGap)});
    const float capacity = (frame.Along() / result.dpi - ends - 2 * sideInset) / m.pitch();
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
    p.winW = std::max(1L, std::lround((ends + m.pitch() * result.count) * result.dpi));
    p.winH = p.barH = std::max(1L, std::lround(m.body() * result.dpi));
    p.margin = std::lround(m.bottomGap * result.dpi);
    result.panel = atrium::PlaceBarWindow(p);
    if (m.alignment) {
        const LONG spare = LONG(frame.Along()) - p.winW;
        const LONG inset = std::min(std::lround(sideInset * result.dpi), spare / 2);
        auto logical = frame.FromArea(result.panel);
        OffsetRect(&logical, (m.alignment == 1 ? inset : spare - inset) - logical.left, 0);
        result.panel = frame.ToArea(logical);
    }
    return result;
}

// Always sample the wave on the resting grid so icons never chase the mouse.
inline float centerX(int index, int count, int width, float dpi, const DockMetrics& m = {})
{
    return index == count ? width - menuInset * dpi : (padding + m.pitch() * (index + .5f)) * dpi;
}

inline int hit(POINT client, const Art& art, float dpi)
{
    const int count = int(art.tiles.size());
    if (!std::isfinite(dpi) || dpi <= 0) return -1;
    const auto& m = art.metrics;
    const LONG length = std::lround((ends + m.pitch() * count) * dpi);
    const LONG depth = std::lround(m.body() * dpi);
    const bool side = vertical(m.edge);
    const atrium::EdgeFrame frame(barEdge(m.edge), RECT{0, 0, side ? depth : length, side ? length : depth});
    // Transform a pixel cell so reflected edges preserve half-open hit bounds.
    const auto cell = frame.FromArea(RECT{client.x, client.y, client.x + 1, client.y + 1});
    const float x = cell.left / dpi, y = cell.top / dpi;
    if (x < 10 || x > ends + m.pitch() * count - 10 || y < 0 || y >= m.body() - 2) return -1;
    if (art.row.tiles().size() == art.tiles.size()) {
        if (const int i = art.row.hit(x, y); i >= 0) return i;
    }
    // Preserve the larger button targets in the gaps, on running markers,
    // and while collapsing the wave for drag and drop.
    return std::clamp(int((x - padding) / m.pitch()), 0, count);
}

inline POINT menuAnchor(RECT panel, int index, const Art& art, float dpi)
{
    const atrium::EdgeFrame frame(barEdge(art.metrics.edge), panel);
    const auto tile = tileRect(index, panel.right - panel.left, panel.bottom - panel.top, dpi, art);
    const LONG along = vertical(art.metrics.edge) ? (tile.top + tile.bottom) / 2 : (tile.left + tile.right) / 2;
    return frame.ToArea(POINT{along, -std::lround(padding * dpi)});
}

// A tap can finish before the next frame. Give it an immediate two-percent
// inset and let the same spring finish pressing or rebound on release.
inline void setPressed(Art& art, int index, bool reduced)
{
    reduced = reduced || !art.metrics.strength;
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
    const auto& m = art.metrics;
    reduced = reduced || !m.strength;
    const auto count = int(art.tiles.size());
    const int hot = reduced ? -1 : (art.hovered >= 0 ? art.hovered : art.focused);
    const bool dragging = art.pressed >= 0 && art.pressed != art.hovered;
    const bool immediate = snap || reduced;
    const motion::Grid grid{padding + m.pitch() / 2, m.body() - m.baseline() + m.icon / 2,
                            m.icon, m.pitch(), double(m.peak()) / m.icon, motion::Curve::MacDock, true};
    std::optional<double> focus;
    if (hot >= 0 && hot < count) {
        focus = grid.firstCenter + grid.pitch * hot;
        if (art.hovered >= 0 && pointerX && std::isfinite(*pointerX) && dpi > 0)
            focus = std::clamp(*pointerX / dpi, grid.firstCenter, grid.firstCenter + grid.pitch * (count - 1));
    }
    const double ms = std::isfinite(elapsedMs) ? std::clamp(elapsedMs, 0., 100.) : 0;
    const bool moving = art.row.advance(grid, art.tiles.size(), focus, elapsedMs / 1000., immediate, dragging);
    art.deferLabel = art.hovered >= 0 && pointerX && art.pressed < 0 && art.row.deferLabel();
    using namespace lume::platform::windows;
    const float dt = float(ms / 1000.);
    const bool menu = stepSpring(art.menuZoom, !dragging && hot == count ? m.strength : 0.f, dt,
                                 MagnifyOmega, MagnifyZeta, immediate || dragging);
    const bool down = art.pressed >= 0;
    const float depth = reduced ? 1.f : .25f + .75f * m.strength;
    const bool pressing = stepSpring(art.pressDepth, down ? depth : 0.f, dt,
                                    SlideOmega * (down ? 2.5f : 1.5f), SlideZeta, immediate || dragging);
    if (!down && !pressing) art.released = -1;
    art.trackPixels(dpi);
    return moving || menu || pressing;
}

} // namespace vitra::dock::layout
