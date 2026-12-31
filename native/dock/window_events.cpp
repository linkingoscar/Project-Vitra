// Adapted from Atrium Desktop 8fda9ca, native/core/shell/task_model.cpp
// (TaskModel::Impl hooks, WinEventProc, OnEvent) and displays.cpp
// (ShouldSkipCoverWindow, FillsMonitor). MIT, see third-party/atrium-dock/LICENSE.
// Copyright (c) 2026 wynter-yaxley and Atrium Desktop contributors
#include "window_events.h"
#include "shell/displays.h"

#include <dwmapi.h>
#include <oleacc.h>
#include <algorithm>
#include <iterator>
#include <tuple>

namespace vitra::dock {
namespace {
thread_local WindowEvents* listener{};
thread_local WPARAM sequence{};
}

bool WindowEvents::start(HWND recipient, DWORD sourceProcess)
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
    listener = this;
    return true;
}

void WindowEvents::stop()
{
    if (listener == this) listener = nullptr;
    owner = nullptr;
    pending = 0;
    for (auto& hook : hooks) {
        if (hook) UnhookWinEvent(hook);
        hook = nullptr;
    }
}

void CALLBACK WindowEvents::received(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG object,
                                      LONG child, DWORD, DWORD)
{
    auto* self = listener;
    if (!self || self->pending || !hwnd || object != OBJID_WINDOW || child != CHILDID_SELF) return;
    if (std::find(self->hooks.begin(), self->hooks.end(), hook) == self->hooks.end()) return;
    if (event == EVENT_OBJECT_LOCATIONCHANGE && hwnd != GetForegroundWindow()) return;
    // An already destroyed window may have no parent. Treat the notification
    // solely as invalidation, never retain, enumerate or activate its HWND.
    if (event != EVENT_OBJECT_DESTROY && event != EVENT_SYSTEM_FOREGROUND &&
        GetAncestor(hwnd, GA_ROOT) != hwnd) return;
    if (listener != self || self->pending) return;
    if (!++sequence) ++sequence;
    if (PostMessageW(self->owner, changed, sequence, 0)) self->pending = sequence;
}

bool WindowEvents::consume(WPARAM ticket)
{
    if (!ticket || ticket != pending) return false;
    pending = 0;
    return true;
}

bool primaryFullscreen(HWND own, HMONITOR primary)
{
    const HWND front = GetForegroundWindow();
    if (!front || front == own || front == GetShellWindow() || front == GetDesktopWindow() ||
        !IsWindowVisible(front) || IsIconic(front) || !primary ||
        MonitorFromWindow(front, MONITOR_DEFAULTTONULL) != primary) return false;
    DWORD pid{}, cloaked{};
    if (!GetWindowThreadProcessId(front, &pid) || pid == GetCurrentProcessId()) return false;
    if (SUCCEEDED(DwmGetWindowAttribute(front, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return false;
    wchar_t type[64]{};
    if (!GetClassNameW(front, type, ARRAYSIZE(type))) return false;
    for (auto ignored : {L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"})
        if (lstrcmpW(type, ignored) == 0) return false;

    MONITORINFO info{sizeof(info)};
    RECT outer{};
    if (!GetMonitorInfoW(primary, &info) || !GetWindowRect(front, &outer)) return false;
    RECT frame = outer;
    if (FAILED(DwmGetWindowAttribute(front, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof(frame)))) frame = outer;
    const auto style = DWORD(GetWindowLongPtrW(front, GWL_STYLE));
    if (!atrium::IsFullscreenWindowBounds(outer, frame, info.rcMonitor, info.rcWork, style,
                                           IsZoomed(front) != FALSE)) return false;
    // A normal frame can extend past all four edges without the content
    // actually covering the monitor. Match the one-pixel DWM inset allowance.
    RECT client{};
    if (!GetClientRect(front, &client)) return false;
    SetLastError(ERROR_SUCCESS);
    if (!MapWindowPoints(front, nullptr, reinterpret_cast<POINT*>(&client), 2) && GetLastError()) return false;
    const auto& m = info.rcMonitor;
    return client.left <= m.left + 1 && client.top <= m.top + 1 &&
           client.right >= m.right - 1 && client.bottom >= m.bottom - 1;
}

} // namespace vitra::dock
