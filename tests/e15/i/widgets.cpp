// Real owned windows, no Shell calls, global input or capture source.
#include "e15/i/widgets.h"
#include "e15/g/timing.h"
#include "dock/visuals.h"
#include <array>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace {
using namespace vitra::e15;

void check(bool ok, const char* reason)
{
    if (!ok) throw std::runtime_error(reason);
}

// CTest-only. Measure contiguous keyboard updates in one real layered
// window at a time. Do not infer monitor cadence from the message pump.
void measure(HWND owner)
{
    constexpr Context ctx{1, 1, 1, 1};
    constexpr std::array layout{
        Placement{1, 1, Surface::Clock, 16, 16, 312, 192},
        Placement{2, 1, Surface::Calendar, 340, 16, 320, 280}
    };
    std::array<FrameSample, 32> samples{};
    std::size_t count{};
    std::uint64_t active{};
    WidgetRoutes routes;
    routes.sample = [&](std::uint64_t id, FrameSample event) {
        if (active && id == active) {
            if (count < samples.size()) samples[count] = event;
            ++count;
        }
    };
    Widgets views;
    check(views.create(owner, std::move(routes)) &&
          views.update(ctx, {0, 0, 900, 580}, 120, layout, false, false, false), "measurement layout");
    std::ofstream out("widget-events.json", std::ios::trunc);
    out << R"({"streams":[)";
    bool first = true;
    for (unsigned round = 1; round <= 3; ++round) {
        for (const auto& item : layout) {
            const bool clock = item.kind == Surface::Clock;
            const auto layer = clock ? Layer::Clock : Layer::Calendar;
            const auto window = views.window(item.id);
            check(window && IsWindowVisible(window), "measurement widget not visible");
            const auto input = [&](std::size_t i) {
                SendMessageW(window, WM_KEYDOWN, clock ? VK_RETURN : (i % 2 ? VK_PRIOR : VK_NEXT), 0);
            };
            for (int i = 0; i < 4; ++i) input(i);
            count = 0;
            active = item.id;
            const auto start = g::nowUs();
            for (std::size_t i = 0; i < samples.size(); ++i) input(i);
            const auto end = g::nowUs();
            active = 0;
            check(end > start && count == samples.size(), "incomplete widget observations");
            if (!first) out << ',';
            first = false;
            out << R"({"kind":"submit","scene":")" << (clock ? "clock-format" : "calendar-page")
                << R"(","layer":)" << unsigned(layer)
                << R"(,"window":{"screen":)" << ctx.screen << R"(,"epoch":)" << ctx.epoch
                << R"(,"round":)" << round << R"(,"start_us":0,"end_us":)" << end - start
                << R"(,"hz":null,"fixed":false},"events":[)";
            for (std::size_t i = 0; i < count; ++i) {
                const auto& e = samples[i];
                check(e.layer == layer && e.submitted && validSample(e) && e.timeUs >= start &&
                      e.timeUs <= end && (!i || follows(samples[i-1], e)), "invalid widget observation");
                if (i) out << ',';
                out << R"({"screen":)" << ctx.screen << R"(,"epoch":)" << ctx.epoch
                    << R"(,"round":)" << round << R"(,"layer":)" << unsigned(e.layer)
                    << R"(,"frame":)" << e.frame << R"(,"time_us":)" << e.timeUs - start
                    << R"(,"reasons":)" << unsigned(e.reasons) << R"(,"copied_bytes":)" << e.copiedBytes
                    << R"(,"submitted":true})";
            }
            out << "]}";
        }
    }
    out << "]}";
    out.close();
    check(bool(out), "widget statistics write failed");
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
    Context ctx{9, 10, 1, 12};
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
    const auto hasSecondsAndPeriod = [](HWND w) {
        wchar_t label[128]{};
        check(GetWindowTextW(w, label, ARRAYSIZE(label)) > 0, "missing clock caption");
        const std::wstring text(label);
        return std::count(text.begin(), text.end(), L':') == 2 &&
               (text.find(L" AM") != text.npos || text.find(L" PM") != text.npos);
    };
    key(clock, VK_RETURN); // 12-hour
    key(clock, VK_TAB);
    key(clock, VK_RETURN); // seconds
    key(calendar, VK_NEXT);
    key(calendar, VK_HOME);
    check(submitted >= count + 5 && hasSecondsAndPeriod(clock), "independent clock/calendar interaction");
    const auto seconds = MAKELPARAM(260, 200);
    SendMessageW(clock, WM_LBUTTONDOWN, MK_LBUTTON, seconds);
    check(GetCapture() == clock, "seconds control press");
    for (unsigned i = 0; i < 4; ++i) {
        ++ctx.epoch; // Retract / reveal while staying on the same monitor.
        check(update() && GetCapture() != clock && clock == views.window(1) && calendar == views.window(2) &&
              views.subscriptions() == 3 && IsWindowVisible(clock), "capture restart replaced widgets");
        SendMessageW(clock, WM_LBUTTONUP, 0, seconds);
        check(hasSecondsAndPeriod(clock), "expired release or clock preference loss");
    }
    check(views.openCalendar(button, button), "open before epoch change");
    ++ctx.epoch;
    check(update() && !IsWindowVisible(popup) && views.subscriptions() == 3,
          "old popup survived capture epoch");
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
    SendMessageW(clock, WM_LBUTTONDOWN, MK_LBUTTON, seconds);
    key(clock, VK_F4);
    SendMessageW(clock, WM_LBUTTONUP, 0, seconds);
    check(stopped == 2 && GetCapture() != clock && hasSecondsAndPeriod(clock),
          "F4 retained an active clock gesture");
    SendMessageW(calendar, WM_CLOSE, 0, 0);
    check(hidden == 2 && views.window(2) == calendar, "hide intent must await durable layout");
    items[1].visible = false;
    check(update() && !views.window(2) && views.subscriptions() == 2 && views.window(1) == clock,
          "remove one calendar");
    ++ctx.topology;
    check(update() && !hasSecondsAndPeriod(views.window(1)), "clock settings crossed screen identity");
    ctx.screen = 10;
    check(update() && !views.window(1) && views.window(3) && views.subscriptions() == 2,
          "clock remained on a different screen");
    ctx.screen = 9;
    check(update() && views.openCalendar(button, button), "open before lock");
    check(views.update(ctx, work, 120, items, true, true, false), "lock");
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

int main(int argc, char** argv)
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
        if (argc == 2 && std::string_view(argv[1]) == "--events") measure(owner);
        else exercise(owner);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "widgets: %s\n", e.what());
        result = 1;
    }
    if (owner) DestroyWindow(owner);
    Gdiplus::GdiplusShutdown(token);
    return result;
}
