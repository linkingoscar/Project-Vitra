// Real owned windows, no Shell calls, global input or capture source.
#include "e15/i/widgets.h"
#include "dock/visuals.h"
#include <array>
#include <cstdio>
#include <stdexcept>

namespace {
using namespace vitra::e15;

void check(bool ok, const char* reason)
{
    if (!ok) throw std::runtime_error(reason);
}

void exercise(HWND owner)
{
    HWND button = CreateWindowExW(0, L"BUTTON", L"时间", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        12, 4, 96, 30, owner, nullptr, GetModuleHandleW(nullptr), nullptr);
    check(button != nullptr, "clock anchor");
    Widgets views;
    unsigned pinned{}, stopped{}, submitted{};
    std::uint64_t hidden{};
    check(views.create(owner, {
        [&] { ++pinned; }, [&] { ++stopped; }, {},
        [&](std::uint64_t id) { hidden = id; },
        [&](std::uint64_t, FrameSample sample) { if (sample.submitted) ++submitted; }
    }), "widget session");
    const RECT work{0, 50, 980, 662};
    const Context ctx{9, 10, 1, 12};
    auto items = std::array{
        Placement{1, 9, Surface::Clock, 20, 12, 312, 192},
        Placement{2, 9, Surface::Calendar, 364, 12, 320, 280},
        Placement{3, 10, Surface::Calendar, 10, 12, 320, 280}
    };
    const auto update = [&] { return views.update(ctx, work, 120, items, true, false, false); };
    check(!views.subscriptions() && update(), "initial layout");
    const auto clock = views.window(1), calendar = views.window(2), popup = views.popup();
    check(clock && calendar && IsWindowVisible(clock) && IsWindowVisible(calendar) &&
          !views.window(3) && !IsWindowVisible(popup) && views.subscriptions() == 3 &&
          views.time().size() == 5 && !views.date().empty(), "visible subscriptions");
    RECT at{};
    check(GetWindowRect(clock, &at) && at.left == 25 && at.top == 65 &&
          at.right - at.left == 390 && at.bottom - at.top == 240, "R placement projection");
    const unsigned count = submitted;
    check(count >= 2 && update() && views.window(1) == clock && submitted == count,
          "idle update recreated or repainted widget");
    const auto key = [](HWND w, WPARAM vk) { SendMessageW(w, WM_KEYDOWN, vk, 0); };
    key(clock, VK_TAB);
    key(clock, VK_RETURN);
    key(calendar, VK_NEXT);
    key(calendar, VK_HOME);
    check(submitted >= count + 4, "independent clock/calendar interaction");
    check(views.openCalendar(button, button) && IsWindowVisible(popup) &&
          views.subscriptions() == 4, "anchored popup");
    check(GetWindowRect(popup, &at) && at.left >= work.left && at.top >= work.top &&
          at.right <= work.right && at.bottom <= work.bottom, "work area overflow");
    const auto month = submitted;
    SendMessageW(popup, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
    key(popup, VK_HOME);
    check(submitted >= month + 2, "mouse paging and today");
    key(popup, VK_ESCAPE);
    check(!IsWindowVisible(popup) && views.subscriptions() == 3 && GetFocus() == button,
          "Esc focus or timer leak");
    check(views.openCalendar(button, button), "reopen calendar");
    for (int i = 0; i < 5; ++i) key(popup, VK_TAB);
    key(popup, VK_RETURN);
    check(pinned == 1 && !IsWindowVisible(popup), "pin intent");
    check(views.openCalendar(button, button), "open before presentation");
    key(popup, VK_F4);
    check(stopped == 1 && !IsWindowVisible(popup), "F4 did not dismiss popup");
    SendMessageW(calendar, WM_CLOSE, 0, 0);
    check(hidden == 2 && views.window(2) == calendar, "hide intent must await durable layout");
    items[1].visible = false;
    check(update() && !views.window(2) && views.subscriptions() == 2 && views.window(1) == clock,
          "remove one calendar");
    views.suspend();
    check(!views.subscriptions() && !views.window(1) && !IsWindowVisible(popup) &&
          !views.openCalendar(button, button), "suspension did not park feed");
    for (unsigned i = 0; i < 8; ++i) {
        check(update() && views.subscriptions() == 2, "resume");
        views.suspend();
    }
    check(!views.update({}, work, 120, items, true, false, false) && !views.subscriptions(),
          "unbound screen");
    views.shutdown();
    check(!IsWindow(popup) && !views.subscriptions(), "window or timer leak");
    std::puts("E15 widgets: shared feed, placement, idle skip, popup, pin, stop, resume and cleanup passed");
}
} // namespace

int main()
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ULONG_PTR token{};
    Gdiplus::GdiplusStartupInput input;
    if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok) return 1;
    HWND owner = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP | WS_VISIBLE,
        0, 0, 124, 40, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    int result = 0;
    try {
        check(owner != nullptr, "test owner");
        exercise(owner);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "widgets: %s\n", e.what());
        result = 1;
    }
    if (owner) DestroyWindow(owner);
    Gdiplus::GdiplusShutdown(token);
    return result;
}
