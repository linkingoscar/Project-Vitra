#pragma once
// Test hosts only. The owner and its real child exchange opaque round numbers
// and window handles. No test command or new signal enters Displays::Channel.
#include "displays.h"
#include <atomic>
#include <thread>

namespace vitra::dock::display_replay {

// Use holdExit before removing the injected screen, then re-add the same
// key and releaseExit. Keep the replacement's receipt gated until its stale
// attempt has been observed through poll(). No sleep controls the ordering.
struct Timeline {
    HWND owner;

    bool holdExit(HWND child) const { return SetPropW(owner, L"R5HoldExit", child) != FALSE; }
    void releaseExit() const { RemovePropW(owner, L"R5HoldExit"); }
    bool holdReceipt() const { return SetPropW(owner, L"R5HoldReceipt", owner) != FALSE; }
    void releaseReceipt() const { RemovePropW(owner, L"R5HoldReceipt"); }
    bool holdingReceipt() const { return GetPropW(owner, L"R5HoldReceipt") != nullptr; }
    bool inject(LONG old) const
    {
        return old > 0 && SetPropW(owner, L"R5Inject", HANDLE(UINT_PTR(old)));
    }
    void clearInjection() const { RemovePropW(owner, L"R5Inject"); }
    LONG injected() const { return LONG(UINT_PTR(GetPropW(owner, L"R5Inject"))); }
    static LONG attempted(HWND panel) { return LONG(UINT_PTR(GetPropW(panel, L"R5Attempted"))); }
    static LONG waiting(HWND panel) { return LONG(UINT_PTR(GetPropW(panel, L"R5Waiting"))); }
    static bool closing(HWND panel) { return GetPropW(panel, L"R5Closing") != nullptr; }

    // Call on the child after hiding and joining. An injected receipt can
    // never stand in for the current one. Return true to delay ack or exit.
    bool defer(HWND panel, Displays& screens, LONG request) const
    {
        if (request < 0 && GetPropW(owner, L"R5HoldExit") != panel) return false;
        const auto old = injected();
        if (old > 0 && old != request && attempted(panel) != old) {
            screens.acknowledge(old);
            SetPropW(panel, L"R5Attempted", HANDLE(UINT_PTR(old)));
        }
        if (request < 0) return SetPropW(panel, L"R5Closing", panel) != FALSE;
        if (request > 0 && holdingReceipt()) {
            SetPropW(panel, L"R5Waiting", HANDLE(UINT_PTR(request)));
            return true;
        }
        return false;
    }
};

// A real satellite with a synthetic grant. Its disposable surface, timer,
// brush and worker belong to this process. No capture source is opened.
inline int satellite(HWND input, HWND owner, Displays& screens, bool third, void (*pump)())
{
    if (third) {
        if (screens.requested() <= 0 || !SetPropW(owner, L"R4Third", input)) return 10;
        screens.ready();
        while (screens.connected()) {
            screens.heartbeat();
            if (const auto round = screens.requested(); round > 0) screens.acknowledge(round);
            pump();
        }
        return 0;
    }
    if (!SetPropW(input, L"R5Owner", owner) || !SetPropW(owner, L"R4Panel", input)) return 11;
    screens.ready();
    HWND visual{};
    HBRUSH brush{};
    std::atomic_bool observed{};
    std::jthread worker;
    LONG previous{};
    // A replug during F4 must not start the grant left on the old panel.
    HANDLE grant = screens.requested() > 0 ? GetPropW(owner, L"R4Grant") : nullptr;
    const Timeline timeline{owner};
    const auto retire = [&] {
        worker.join();
        if (worker.joinable() || !KillTimer(visual, 1) || !DestroyWindow(visual) ||
            IsWindow(visual) || !DeleteObject(brush)) return false;
        GdiFlush();
        visual = nullptr;
        brush = nullptr;
        RemovePropW(input, L"R4Surface");
        RemovePropW(input, L"R4Held");
        return SetPropW(input, L"R4Retired", grant) != FALSE;
    };
    while (screens.connected()) {
        screens.heartbeat();
        const auto round = screens.requested();
        if (round < 0) break;
        if (round > 0) {
            if (visual && IsWindowVisible(visual)) ShowWindow(visual, SW_HIDE);
            if (visual && IsWindowVisible(visual)) return 12;
            if (previous && previous != round) {
                screens.acknowledge(previous);
                SetPropW(input, L"R4Stale", HANDLE(UINT_PTR(previous)));
            }
            previous = round;
            if (worker.joinable()) {
                if (!observed || GetPropW(owner, L"R4Hold")) {
                    if (observed) SetPropW(input, L"R4Held", HANDLE(UINT_PTR(round)));
                    pump();
                    continue;
                }
                if (!retire()) return 13;
            }
            // Deliberately allow a new F4 between reading the request and
            // sending this receipt. Displays must reject the previous round.
            if (!timeline.defer(input, screens, round)) screens.acknowledge(round);
        } else {
            if (previous) {
                SetPropW(input, L"R4Released", grant);
                previous = 0;
            }
            // A direct-disconnect grant belongs only to the current panel.
            // Older F4 replays intentionally keep a stale owner-side grant.
            const auto local = GetPropW(input, L"R4LocalGrant");
            const auto next = local ? local : GetPropW(owner, L"R4Grant");
            if (next && next != grant) {
                if (worker.joinable() || visual || brush) return 14;
                grant = next;
                visual = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"",
                    WS_POPUP, 0, 0, 1, 1, input, nullptr, GetModuleHandleW(nullptr), nullptr);
                brush = CreateSolidBrush(RGB(4, 5, 6));
                if (!visual || !brush || !SetTimer(visual, 1, 60000, nullptr)) return 15;
                ShowWindow(visual, SW_SHOWNOACTIVATE);
                if (!IsWindowVisible(visual)) return 16;
                observed = false;
                worker = std::jthread([&](std::stop_token token) {
                    while (!token.stop_requested() && !screens.stopPending()) Sleep(1);
                    observed = true;
                    while (!token.stop_requested() && GetPropW(owner, L"R4Hold")) Sleep(1);
                });
                SetPropW(input, L"R4Surface", visual);
                SetPropW(input, L"R4Started", grant);
            } else if (!grant && !worker.joinable() && !visual && !brush && !screens.stopPending()) {
                if (const auto probe = GetPropW(input, L"R5CheckSolid"))
                    SetPropW(input, L"R5Solid", probe);
            }
        }
        pump();
    }
    if (screens.requested() < 0) {
        if (worker.joinable()) {
            ShowWindow(visual, SW_HIDE);
            // The unblocked direct-disconnect worker must retire on the
            // real terminal signal. F4 may have a deliberately held worker.
            if (!screens.stopPending()) return 19;
            if (!GetPropW(input, L"R4LocalGrant")) worker.request_stop();
            if (!retire()) return 13;
        }
        // Keep the panel, process, mapping and per-screen mutex alive even
        // after terminal close. Never keep the visual or capture worker.
        const auto deadline = GetTickCount64() + 10000;
        while (timeline.defer(input, screens, screens.requested())) {
            if (GetTickCount64() >= deadline) return 18;
            pump();
        }
    }
    return worker.joinable() || visual || brush ? 17 : 0;
}

} // namespace vitra::dock::display_replay
