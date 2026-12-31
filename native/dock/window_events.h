#pragma once

#include <windows.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <array>
#include <functional>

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

    // Runs before refresh coalescing. Only invalidate existing values here,
    // never call into the destroyed window or pump messages.
    using Retire = std::function<void(HWND)>;
    bool start(HWND owner, DWORD sourceProcess = 0, Retire onDestroy = {});
    bool active() const { return owner != nullptr; }
    void stop();
    bool waiting(WPARAM ticket) const { return ticket && ticket == pending; }
    bool consume(WPARAM ticket);

private:
    friend bool primaryFullscreen(HWND own, HMONITOR monitor, bool refresh);
    static void CALLBACK received(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD);
    HWND owner{};
    Retire retire;
    std::array<HWINEVENTHOOK, 6> hooks{};
    WPARAM pending{};
    Microsoft::WRL::ComPtr<IVirtualDesktopManager> desktops;
};

// Windows supplied in Z order. Stop only on a fullscreen client or proven
// complete occlusion. A smaller foreground app never clears the rest of the
// monitor. Unknown visibility can block capture but never proves occlusion.
namespace coverage {
enum class Visibility { Visible, Hidden, Minimized, Cloaked, OtherDesktop, Unknown };
struct Candidate {
    RECT outer{}, frame{}, client{};
    DWORD style{}, extended{};
    bool zoomed{}, clientKnown{};
    Visibility visibility{Visibility::Visible};
};
class Survey {
public:
    explicit Survey(const MONITORINFO& bounds);
    ~Survey();
    Survey(const Survey&) = delete;
    Survey& operator=(const Survey&) = delete;
    // Returns true when no lower window can change the decision.
    bool visit(const Candidate& candidate);
    bool fullscreen() const { return blocked; }

private:
    MONITORINFO info;
    HRGN exposed{}, patch{};
    bool blocked{};
};
} // namespace coverage

// Request a fresh snapshot when opening a capture source, even if no
// WinEvent has arrived yet. Regular display ticks can use the cached result.
bool primaryFullscreen(HWND own, HMONITOR monitor, bool refresh = false);

} // namespace vitra::dock
