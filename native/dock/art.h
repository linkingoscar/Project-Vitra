#pragma once

#include <windows.h>
#include "icon_image.h"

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
    std::vector<float> emphasis;
    int hovered{-1}, focused{-1}, pressed{-1};
    bool live{}, frost{};
    std::wstring message;
};

// Overlay-local physical pixels, including the clear space above the glass.
// The Vitra menu immediately follows the last app.
RECT tileRect(int index, int width, int height, float scale, const Art& state);
void paintArt(void* pixels, int width, int height, float scale, const Art& state);

} // namespace vitra::dock
