#pragma once

#include <windows.h>
#include "hover_motion.h"
#include "icon_image.h"
#include "lume_dock_spring.h"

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
};

struct Art {
    std::vector<Tile> tiles;
    motion::HoverRow row;
    lume::platform::windows::DockSpring menuZoom, pressDepth;
    int hovered{-1}, focused{-1}, pressed{-1}, released{-1};
    bool live{}, frost{};
    std::wstring message;

    // A spring can keep settling after the last visible pixel change. Only
    // motion updates may skip a paint. Icon and status updates still draw.
    struct MotionFrame {
        std::array<RECT, motion::HoverRow::capacity + 1> bounds{};
        int count{-1}, hovered{-1}, focused{-1}, pressed{-1};
    } previous;
    bool motionChanged{true};
    void trackPixels(float dpi);

    void resetMotion()
    {
        row.reset();
        menuZoom = {};
        pressDepth = {};
        released = -1;
        previous.count = -1;
        motionChanged = true;
    }
};

// Overlay-local physical pixels, including the clear space above the glass.
// The Vitra menu immediately follows the last app.
RECT tileRect(int index, int width, int height, float scale, const Art& state);
void paintArt(void* pixels, int width, int height, float scale, const Art& state);

} // namespace vitra::dock
