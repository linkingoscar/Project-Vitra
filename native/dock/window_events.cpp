// Adapted from Atrium Desktop 8fda9ca, native/core/shell/task_model.cpp
// (TaskModel::Impl hooks, WinEventProc, OnEvent) and displays.cpp
// (ShouldSkipCoverWindow, FrontAppWindowOnMonitor, FillsMonitor, TilesFill).
// MIT, see third-party/atrium-dock/LICENSE.
// Copyright (c) 2026 wynter-yaxley and Atrium Desktop contributors
#include "window_events.h"
#include "shell/displays.h"

#include <dwmapi.h>
#include <oleacc.h>
#include <algorithm>
#include <iterator>
#include <tuple>
#include <utility>

namespace vitra::dock {
namespace {
thread_local WindowEvents* listener{};
thread_local WPARAM sequence{};
// Each Dock runs on its own STA and owns a single display. Changing display,
// session, owner or foreground invalidates the snapshot without retaining any
// window title or application identity.
struct CoverCache {
    HWND owner{}, foreground{};
    HMONITOR monitor{};
    MONITORINFO info{};
    ULONGLONG checked{};
    bool full{}, dirty{}, scanning{};
};
thread_local CoverCache cache{};
}

bool WindowEvents::start(HWND recipient, DWORD sourceProcess, Retire onDestroy)
{
    if (listener || !recipient || GetWindowThreadProcessId(recipient, nullptr) != GetCurrentThreadId())
        return false;
    struct Range { DWORD first, last; };
    constexpr Range ranges[]{
        {EVENT_OBJECT_CREATE, EVENT_OBJECT_HIDE},
        {EVENT_OBJECT_NAMECHANGE, EVENT_OBJECT_NAMECHANGE},
        {EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED},
        {EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND},
        {EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND},
        {EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE},
    };
    static_assert(std::size(ranges) == std::tuple_size_v<decltype(hooks)>);
    for (size_t i = 0; i < hooks.size(); ++i) {
        hooks[i] = SetWinEventHook(ranges[i].first, ranges[i].last, nullptr, received, sourceProcess, 0,
                                   WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        if (!hooks[i]) {
            stop(); // Keep the poll fallback on a partial installation.
            return false;
        }
    }
    owner = recipient;
    retire = std::move(onDestroy);
    CoCreateInstance(CLSID_VirtualDesktopManager, nullptr, CLSCTX_INPROC_SERVER,
                     IID_PPV_ARGS(desktops.GetAddressOf()));
    cache.dirty = true;
    listener = this;
    return true;
}

void WindowEvents::stop()
{
    if (listener == this) { listener = nullptr; cache.dirty = true; }
    owner = nullptr;
    retire = {};
    pending = 0;
    for (auto& hook : hooks) {
        if (hook) UnhookWinEvent(hook);
        hook = nullptr;
    }
    desktops.Reset();
}

void CALLBACK WindowEvents::received(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG object,
                                      LONG child, DWORD, DWORD)
{
    auto* self = listener;
    if (!self || !hwnd || object != OBJID_WINDOW || child != CHILDID_SELF) return;
    if (std::find(self->hooks.begin(), self->hooks.end(), hook) == self->hooks.end()) return;
    // An already destroyed window may have no parent. Treat the notification
    // solely as invalidation, never retain, enumerate or activate its HWND.
    if (event != EVENT_OBJECT_DESTROY && event != EVENT_SYSTEM_FOREGROUND &&
        GetAncestor(hwnd, GA_ROOT) != hwnd) return;
    if (event != EVENT_OBJECT_NAMECHANGE) cache.dirty = true;
    // The same process may create a window of the same class with the
    // recycled HWND before the pending inventory refresh is consumed.
    if (event == EVENT_OBJECT_DESTROY && self->retire) self->retire(hwnd);
    // Moving a non-foreground window can expose fullscreen pixels on this
    // monitor. Re-evaluate coverage on the next safety tick without forcing
    // the app catalogue to refresh on every move.
    if (event == EVENT_OBJECT_LOCATIONCHANGE && hwnd != GetForegroundWindow()) return;
    if (listener != self || self->pending) return;
    if (!++sequence) ++sequence;
    if (PostMessageW(self->owner, changed, sequence, 0)) self->pending = sequence;
}

bool WindowEvents::consume(WPARAM ticket)
{
    if (!waiting(ticket)) return false;
    pending = 0;
    return true;
}

coverage::Survey::Survey(const MONITORINFO& bounds) : info(bounds)
{
    exposed = CreateRectRgnIndirect(IsRectEmpty(&info.rcWork) ? &info.rcMonitor : &info.rcWork);
    patch = CreateRectRgn(0, 0, 0, 0);
}

coverage::Survey::~Survey()
{
    if (patch) DeleteObject(patch);
    if (exposed) DeleteObject(exposed);
}

bool coverage::Survey::visit(const Candidate& c)
{
    if (c.visibility != Visibility::Visible && c.visibility != Visibility::Unknown) return false;
    const auto& m = info.rcMonitor;
    RECT overlap{};
    if (!IntersectRect(&overlap, &c.outer, &m)) return false;
    if (atrium::IsFullscreenWindowBounds(c.outer, c.frame, m, info.rcWork, c.style, c.zoomed) &&
        (!c.clientKnown || (c.client.left <= m.left + 1 && c.client.top <= m.top + 1 &&
                            c.client.right >= m.right - 1 && c.client.bottom >= m.bottom - 1))) {
        blocked = true;
        return true;
    }
    // Adapt Atrium's tiled coverage test with a native region. Count only
    // opaque, current-desktop windows. Never combine translucent overlays
    // or the invisible resize border into a reason to resume capture.
    if (c.visibility == Visibility::Unknown || !c.clientKnown || !exposed || !patch ||
        (c.extended & (WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOREDIRECTIONBITMAP)) ||
        !IntersectRect(&overlap, &c.frame, &m)) return false;
    if (!SetRectRgn(patch, overlap.left, overlap.top, overlap.right, overlap.bottom)) return false;
    return CombineRgn(exposed, exposed, patch, RGN_DIFF) == NULLREGION;
}

namespace {
struct Scan {
    HWND own{}, shell{};
    RECT monitor{};
    IVirtualDesktopManager* desktops{};
    coverage::Survey& survey;
    bool decided{};
};

BOOL CALLBACK inspectCover(HWND window, LPARAM param)
{
    auto& scan = *reinterpret_cast<Scan*>(param);
    if (window == scan.own || window == scan.shell || window == GetDesktopWindow() ||
        !IsWindowVisible(window) || IsIconic(window)) return TRUE;
    DWORD pid{};
    if (!GetWindowThreadProcessId(window, &pid) || pid == GetCurrentProcessId()) return TRUE;
    coverage::Candidate c;
    RECT overlap{};
    if (!GetWindowRect(window, &c.outer) || !IntersectRect(&overlap, &c.outer, &scan.monitor)) return TRUE;
    c.extended = DWORD(GetWindowLongPtrW(window, GWL_EXSTYLE));
    // A browser's fullscreen video can be an owned popup.
    if (!(c.extended & WS_EX_APPWINDOW) && (c.extended & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)))
        return TRUE;
    wchar_t type[64]{};
    if (!GetClassNameW(window, type, ARRAYSIZE(type))) return TRUE;
    for (auto ignored : {L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd",
                         L"Windows.Internal.Shell.TabProxyWindow", L"#32768"})
        if (lstrcmpW(type, ignored) == 0) return TRUE;
    DWORD cloaked{};
    if (FAILED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))))
        c.visibility = coverage::Visibility::Unknown;
    else if (cloaked) return TRUE;
    BOOL current{};
    if (scan.desktops) {
        if (FAILED(scan.desktops->IsWindowOnCurrentVirtualDesktop(window, &current)))
            c.visibility = coverage::Visibility::Unknown;
        else if (!current) return TRUE;
    }
    if (FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &c.frame, sizeof(c.frame)))) {
        c.frame = c.outer;
        c.visibility = coverage::Visibility::Unknown;
    }
    c.style = DWORD(GetWindowLongPtrW(window, GWL_STYLE));
    c.zoomed = IsZoomed(window) != FALSE;
    if (GetClientRect(window, &c.client)) {
        SetLastError(ERROR_SUCCESS);
        c.clientKnown = MapWindowPoints(window, nullptr, reinterpret_cast<POINT*>(&c.client), 2) ||
                        GetLastError() == ERROR_SUCCESS;
    }
    DWORD after{};
    if (!GetWindowThreadProcessId(window, &after) || after != pid || !IsWindowVisible(window) ||
        IsIconic(window)) return TRUE;
    scan.decided = scan.survey.visit(c);
    return !scan.decided;
}
} // namespace

bool primaryFullscreen(HWND own, HMONITOR monitor, bool refresh)
{
    if (!monitor) return false;
    if (cache.scanning) return true;
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(monitor, &info)) return true;
    const auto front = GetForegroundWindow();
    const auto now = GetTickCount64();
    const bool same = own == cache.owner && monitor == cache.monitor && front == cache.foreground &&
        EqualRect(&info.rcMonitor, &cache.info.rcMonitor) && EqualRect(&info.rcWork, &cache.info.rcWork);
    if (!refresh && same && !cache.dirty && now - cache.checked < (listener ? 1500 : 500)) return cache.full;

    cache.scanning = true;
    cache.dirty = false;
    // Keep the COM reference alive if the STA pumps a stop or session change.
    Microsoft::WRL::ComPtr<IVirtualDesktopManager> desktops;
    if (listener) desktops = listener->desktops;
    coverage::Survey survey(info);
    Scan scan{own, GetShellWindow(), info.rcMonitor, desktops.Get(), survey};
    const bool enumerated = EnumWindows(inspectCover, reinterpret_cast<LPARAM>(&scan)) != FALSE;
    const bool full = (!enumerated && !scan.decided) || survey.fullscreen();
    cache = {own, front, monitor, info, now, full, cache.dirty, false};
    return full;
}

} // namespace vitra::dock
