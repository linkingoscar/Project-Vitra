#pragma once

#include <windows.h>
#include "hover_motion.h"
#include "icon_image.h"
#include "lume_dock_spring.h"
#include "vitra_glass.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace vitra::dock {

struct Tile {
    std::uint64_t app{};
    std::wstring label;
    unsigned count{};
    bool active{};
    atrium::IconImage icon{}; // Shared immutable pixels, already premultiplied.
    bool attention{};
};

// One resting grid for placement, the hover wave, input and drawing. The
// running markers keep their gutter when either the icon or gap changes.
struct DockMetrics {
    float icon, gap, bottomGap, strength;
    unsigned alignment, edge;
    constexpr DockMetrics(VgDockStyle style = VG_DOCK_STYLE_DEFAULT)
        : icon(float(style.icon_dip)), gap(float(style.spacing)), bottomGap(float(style.margin)),
          strength(style.intensity / 100.f), alignment(style.alignment), edge(style.edge) {}
    constexpr float pitch() const { return icon + gap; }
    constexpr float body() const { return icon + 36; }
    constexpr float baseline() const { return body() / 2 + 1; }
    // Side labels are still horizontal. Reserve room for text on the
    // workspace side without making the input window intercept that area.
    constexpr float overlay() const { return body() + (edge == 2 || edge == 3 ? 216 : 74); }
    constexpr float peak() const { return icon + std::min(16.f, gap - 2) * strength; }
    bool operator==(const DockMetrics&) const = default;
};

struct Art {
    DockMetrics metrics;
    std::vector<Tile> tiles;
    motion::HoverRow row;
    lume::platform::windows::DockSpring menuZoom, pressDepth;
    int hovered{-1}, focused{-1}, pressed{-1}, released{-1};
    bool live{}, frost{}, deferLabel{};
    std::wstring message;

    // A spring can keep settling after the last visible pixel change. Only
    // motion updates may skip a paint. Icon and status updates still draw.
    struct MotionFrame {
        std::array<RECT, motion::HoverRow::capacity + 1> bounds{};
        int count{-1}, hovered{-1}, focused{-1}, pressed{-1};
        bool deferLabel{};
    } previous;
    bool motionChanged{true};
    RECT damage{};
    // Reused only by partial repaints. Keep the same origin and row stride
    // as the committed layer so GDI+ rasterizes identical antialiased edges.
    std::vector<std::uint32_t> scratch;
    void trackPixels(float dpi);

    void resetMotion()
    {
        row.reset();
        menuZoom = {};
        pressDepth = {};
        released = -1;
        deferLabel = false;
        previous.count = -1;
        motionChanged = true;
    }
};

// Physical pixels relative to the supplied panel or its larger art overlay.
// The Vitra menu immediately follows the last app.
RECT tileRect(int index, int width, int height, float scale, const Art& state);
void paintArt(void* pixels, int width, int height, float scale, const Art& state);
// Reuse the caller's existing premultiplied layer. A full paint is required
// for a new bitmap, icon, status or theme. Motion keeps untouched pixels.
RECT repaintArt(void* pixels, int width, int height, float scale, Art& state, bool full = false);
void paintGlyph(HDC dc, RECT rect, const Tile& tile);

} // namespace vitra::dock
