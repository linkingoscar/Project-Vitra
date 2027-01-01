#include "fixture.h"
#include "lume_frame_clock.h"
#include "zen_metrics.h"

namespace {
using namespace vitra::e15;
using namespace vitra::e15::r;
using namespace vitra::e15::r::test;

// Test-only view consumer. No G renderer, application windows or desktop reads.
// Track concrete USER objects and one shared minute timer for the fixture.
struct Views {
    HWND owner;
    std::map<uint64_t, HWND> windows;
    lume::platform::windows::FrameClock frames;
    size_t subscribed{};
    UINT_PTR timer{};

    void sync(Items committed, bool suspended = false)
    {
        size_t demand{};
        for (const auto& p : committed) {
            auto& hwnd = windows[p.id];
            if (!hwnd) {
                hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"",
                    WS_POPUP, 0, 0, 12, 12, owner, nullptr, GetModuleHandleW(nullptr), nullptr);
                check(hwnd != nullptr, "owned view");
            }
            const bool visible = p.visible && !suspended;
            ShowWindow(hwnd, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
            check(bool(IsWindowVisible(hwnd)) == visible, "incorrect visibility");
            if (visible) ++demand;
        }
        std::erase_if(windows, [&](const auto& entry) {
            for (const auto& p : committed)
                if (p.id == entry.first) return false;
            check(DestroyWindow(entry.second) && !IsWindow(entry.second), "orphan after unload");
            return true;
        });
        if (demand && !subscribed) {
            const auto delay = vitra::zen::nextRefreshMs(0, 0, true, false, false);
            check(delay && (timer = SetTimer(owner, 1, *delay, nullptr)), "minute timer");
            frames.Start(owner, WM_APP + 71);
        } else if (!demand && subscribed) {
            frames.Pause();
            check(timer && KillTimer(owner, timer), "timer survived last view");
            timer = 0;
        }
        subscribed = demand;
        check(bool(demand) == frames.Running() && bool(timer) == bool(demand), "idle sampling");
    }
};

struct Counts {
    DWORD user, gdi, handles;
    static Counts current()
    {
        GdiFlush();
        const auto me = GetCurrentProcess();
        Counts c{GetGuiResources(me, GR_USEROBJECTS), GetGuiResources(me, GR_GDIOBJECTS)};
        check(c.user && GetProcessHandleCount(me, &c.handles), "resource counters");
        return c;
    }
};

void interruptions(HWND owner)
{
    // The host translates fullscreen, lock and power events to invalidate().
    // Drive different editing phases, including unexpected HWND destruction.
    Writer writer;
    writer.saved = {{1,11,Surface::Clock,40,40,312,192}};
    Editor e(std::ref(writer));
    unsigned stops{};
    bool preview{};
    EditorWindow window(e, {[] { return 2ull; },
        [&](Context, std::optional<Items> items) { preview = items.has_value(); },
        [&] { ++stops; }});
    auto ctx = initial;
    for (unsigned i = 0; i < 10; ++i) {
        for (unsigned phase = 0; phase < 5; ++phase) {
            ++ctx.epoch;
            check(e.load(ctx, topology(), writer.saved) == Result::Accepted, "wake snapshot");
            const auto hwnd = window.create(owner);
            check(hwnd != nullptr, "reopen after invalidation");
            SendMessageW(hwnd, WM_KEYDOWN, VK_RIGHT, 0);
            check(preview && e.dirty(), "preview before interruption");
            if (phase == 0) {
                SendMessageW(hwnd, WM_KEYDOWN, VK_F4, 0);
            } else if (phase == 1) {
                check(e.begin(1, {120,140}, {}) && e.update({420,420}), "locked during drag");
                window.invalidate();
            } else if (phase == 2) {
                check(e.material(1, Style::Glass), "material preview");
                window.invalidate();
            } else if (phase == 3) {
                SendMessageW(hwnd, WM_DISPLAYCHANGE, 0, 0);
            } else {
                check(DestroyWindow(hwnd) != FALSE, "unexpected destruction");
            }
            check(!IsWindow(hwnd) && !preview && !e.dirty() && !e.dragging() && !writer.calls &&
                  !e.update({100,150}) && e.apply() == Result::Blocked, "late work revived preview");
        }
    }
    check(stops == 10, "F4 delivery count");
    std::puts("R2 editor interruption replay: 10 each F4, drag loss, material loss, display change, owner teardown");
}

void replay(HWND owner)
{
    Writer writer;
    Editor editor(std::ref(writer));
    check(editor.load(initial, topology(), {}) == Result::Accepted, "session");
    uint64_t id{};
    Counts warm{};
    for (int round = 0; round <= 6; ++round) {
        {
            Views views{owner};
            const auto apply = [&] {
                check(editor.apply() == Result::Accepted && writer.valid, "commit");
                views.sync(editor.saved());
            };
            EditorWindow window(editor, {[&] { return ++id; }, {}, [] {}});
            const auto frame = window.create(owner);
            check(frame != nullptr, "editor frame");
            for (int i = 0; i < 100; ++i) {
                const auto a = ++id, b = ++id, c = ++id;
                check(editor.add(a, Surface::Clock,11) && editor.add(b, Surface::Clock,11) &&
                      editor.add(c, Surface::Calendar,22), "add");
                apply();
                const auto survivor = views.windows.at(b);
                check(views.subscribed == 3 && editor.show(a) && editor.show(c), "initial demand");
                apply();
                check(views.subscribed == 1 && IsWindowVisible(survivor), "hidden view still subscribed");
                views.sync(editor.saved(), true);
                check(!views.subscribed && !IsWindowVisible(survivor), "suspend");
                views.sync(editor.saved());
                check(editor.show(a) && editor.show(c), "show");
                apply();
                check(views.subscribed == 3 && editor.remove(a) && editor.remove(c), "unload");
                apply();
                check(views.windows.size() == 1 && views.windows.at(b) == survivor &&
                      views.subscribed == 1 && IsWindowVisible(survivor), "sibling destroyed");
                check(editor.remove(b) && !editor.remove(b), "duplicate close");
                apply();
                check(!views.timer && !views.subscribed && views.windows.empty(), "lingering views");
            }
            SendMessageW(frame, WM_CLOSE, 0, 0);
            check(!IsWindow(frame), "editor remains");
        } // FrameClock destructor joins before releasing the callback owner.
        MSG late{};
        while (PeekMessageW(&late, owner, WM_APP + 71, WM_APP + 71, PM_REMOVE)) {}
        const auto after = Counts::current();
        if (!round) warm = after;
        std::printf("R2 resources round=%d cycles=100 views=0 subscriptions=0 timers=0 user=%lu gdi=%lu handles=%lu\n",
                    round, after.user, after.gdi, after.handles);
        check(after.user <= warm.user && after.gdi <= warm.gdi && after.handles <= warm.handles + 2,
              "resource growth after warm-up");
    }
}
} // namespace

int main()
{
    const auto owner = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP, 0, 0, 1, 1,
                                       nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    check(owner != nullptr, "owner");
    interruptions(owner);
    replay(owner);
    check(DestroyWindow(owner) && !IsWindow(owner), "owner cleanup");
}
