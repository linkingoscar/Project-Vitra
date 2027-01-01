#pragma once
#include <windows.h>
#include <memory>
#include <cstdint>

namespace vitra::dock { class Bar; class Displays; }

namespace vitra::e15 {
class DesktopRuntime {
public:
    static constexpr UINT wake = WM_APP + 93;
    static constexpr UINT present = WM_APP + 94;
    DesktopRuntime(HWND owner, dock::Bar& bar, dock::Displays& displays, bool production);
    ~DesktopRuntime();
    bool create();
    void tick(uint64_t epoch, unsigned edge, bool capture, bool suspended, bool fullscreen, bool demo,
              unsigned satellitesReady);
    void invalidate();
    void refresh();
    bool translate(MSG& msg);
    bool interacting() const;
    bool excluded() const;
    void open(bool focusBar);
    void restore();
    void stop();
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace vitra::e15
