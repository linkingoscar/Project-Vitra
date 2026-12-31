#pragma once

#include "catalog.h"

#include <array>
#include <memory>

namespace vitra::dock {

namespace genie {
// Physical pixel strips, ordered from the trailing edge toward the Dock.
// Empty rows have already drained into the icon and must be hidden.
constexpr int rows = 48;
constexpr double flightSeconds = .400; // Atrium's "fast" preset.
using Strips = std::array<RECT, rows>;
int sliceCount(RECT source, unsigned edge);
Strips strips(RECT window, RECT tile, unsigned edge, float progress, int slices = rows);
// Returns a new GDI region. Ownership transfers only on a successful SetWindowRgn.
HRGN silhouette(const Strips& strips, unsigned edge);
}

// The Dock's UI thread owns the popup and every DWM relationship. Neither
// effect requests a desktop frame or reads window pixels into the process.
class WindowEffects {
public:
    static constexpr UINT selected = WM_APP + 61; // WPARAM = Catalog token
    WindowEffects();
    ~WindowEffects();
    void close();
    bool preview(HWND input, const std::vector<IconSource>& sources, RECT tile, unsigned edge, float dpi,
                 bool reduced = false);
    bool minimize(HWND input, IconSource source, RECT tile, unsigned edge, float dpi);
    bool consumeSelection(WPARAM token);
    void tick();
    bool active() const { return state != nullptr; }
    bool animating() const;
    bool previewing() const;

private:
    struct State;
    std::unique_ptr<State> state;
};

} // namespace vitra::dock
