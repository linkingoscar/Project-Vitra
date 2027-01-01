#pragma once

#include "catalog.h"

#include <array>
#include <memory>

namespace vitra::dock {

struct PreviewSnapshot;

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
    static constexpr UINT selected = WM_APP + 61; // WPARAM = Catalog token, LPARAM = session (legacy 0)
    WindowEffects();
    // Platform inputs for deterministic owned-window fixtures. The default
    // constructor always honors the system client-area animation preference.
    WindowEffects(double (*motionTime)(), bool (*motionEnabled)());
    ~WindowEffects();
    void close();
    bool preview(HWND input, const std::vector<IconSource>& sources, RECT tile, unsigned edge, float dpi,
                 bool reduced = false);
    // Copy a new, strictly increasing opening on this UI thread. Tile uses
    // screen pixels, dpi is a scale. The owner rechecks app and token.
    bool preview(HWND input, const PreviewSnapshot& snapshot, RECT tile, unsigned edge, float dpi,
                 bool reduced = false);
    bool previewKey(WPARAM key);
    bool minimize(HWND input, IconSource source, RECT tile, unsigned edge, float dpi);
    // Visual only, for an already minimized window. False leaves normal
    // restore to the owner. Success yields a new flightSession() to verify.
    bool beginRestore(HWND input, IconSource source, RECT tile, unsigned edge, float dpi);
    // A restore can reverse a minimize while its DWM relationships exist.
    // The owner re-resolves the target before turning and again on landing.
    struct Restore {
        uint64_t session, app, token;
        HWND hwnd;
        DWORD pid;
    };
    uint64_t flightSession() const;
    bool turnBack(uint64_t session, const IconSource& current, RECT tile, unsigned edge);
    std::optional<Restore> tickMotion(); // use in place of tick when handling restore
    bool consumeSelection(WPARAM token);
    bool consumeSelection(WPARAM token, LPARAM session, HWND* recipient = nullptr);
    void tick();
    bool active() const { return state != nullptr; }
    bool animating() const;
    bool previewing() const;
    size_t livePreviews() const;

private:
    bool canAnimate(HWND input, RECT tile, unsigned edge, float dpi) const;
    struct State;
    std::unique_ptr<State> state;
    uint64_t lastSession{};
    uint64_t flightSerial{};
    double (*motionTime)();
    bool (*motionEnabled)();
};

} // namespace vitra::dock
