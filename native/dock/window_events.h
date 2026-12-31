#pragma once

#include <windows.h>
#include <array>

namespace vitra::dock {

// Out-of-context callbacks run on the installing thread. The owner keeps
// pumping messages and calls all methods (including destruction) on that STA.
class WindowEvents {
public:
    static constexpr UINT changed = WM_APP + 38;
    WindowEvents() = default;
    WindowEvents(const WindowEvents&) = delete;
    WindowEvents& operator=(const WindowEvents&) = delete;
    ~WindowEvents() { stop(); }

    bool start(HWND owner, DWORD sourceProcess = 0);
    bool active() const { return owner != nullptr; }
    void stop();
    bool waiting(WPARAM ticket) const { return ticket && ticket == pending; }
    bool consume(WPARAM ticket);

private:
    static void CALLBACK received(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD);
    HWND owner{};
    std::array<HWINEVENTHOOK, 6> hooks{};
    WPARAM pending{};
};

bool primaryFullscreen(HWND own, HMONITOR primary);

} // namespace vitra::dock
