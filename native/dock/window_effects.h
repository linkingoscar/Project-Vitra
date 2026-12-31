#pragma once

#include "catalog.h"

#include <array>
#include <memory>

namespace vitra::dock {

namespace genie {
// Physical pixel strips, ordered from the trailing edge toward the Dock.
// Empty rows have already drained into the icon and must be hidden.
constexpr int rows = 32;
using Strips = std::array<RECT, rows>;
Strips strips(RECT window, RECT tile, unsigned edge, float progress);
}

// The Dock's UI thread owns the popup and every DWM relationship. Neither
// effect requests a desktop frame or reads window pixels into the process.
class WindowEffects {
public:
    static constexpr UINT selected = WM_APP + 61; // WPARAM = Catalog token
    WindowEffects();
    ~WindowEffects();
    void close();
    bool preview(HWND input, const std::vector<IconSource>& sources, RECT tile, unsigned edge, float dpi);
    bool minimize(HWND input, IconSource source, RECT tile, unsigned edge, float dpi);
    bool consumeSelection(WPARAM token);
    void tick();
    bool active() const { return state != nullptr; }

private:
    struct State;
    std::unique_ptr<State> state;
};

} // namespace vitra::dock
