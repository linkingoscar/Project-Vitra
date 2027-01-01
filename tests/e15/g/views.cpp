#include "fixture.h"
#include "e15/g/layers.h"
#include "dock/visuals.h"
#include <vector>

namespace {
using namespace fixture;
using namespace std::chrono;
using Pixels = std::vector<std::uint32_t>;

// A message-only target for real SetTimer/KillTimer. No desktop window, clock
// polling, sleeps or system preference changes are needed to deliver a tick.
struct Owner final : Host {
    HWND window = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                                  GetModuleHandleW(nullptr), nullptr);
    bool ok{true};
    unsigned killed{};
    void replaceWake(Wake next) override
    {
        if (wake.token) {
            if (KillTimer(window, wake.token)) ++killed;
            else ok = false;
        }
        Host::replaceWake(next);
        if (next.token && !SetTimer(window, next.token, next.delayMs, nullptr)) ok = false;
    }
    ~Owner() { if (window) DestroyWindow(window); }
};

void interact()
{
    Host h;
    h.set(2024, 2, 29, 23, 59);
    TimeFeed feed(h);
    TimeView bar(feed, Role::TopBar), popup(feed, Role::Popup), clock(feed, Role::Clock);
    bar.show(true);
    popup.show(true);
    clock.show(true);
    check(bar.click(surface(96, 32), {48, 16}) == Response::OpenCalendar &&
          bar.key(VK_RETURN) == Response::OpenCalendar, "bar time action");
    check(clock.click(surface(312, 192), {92, 160}) == Response::Changed && clock.digits() == L"11:59 PM" &&
          clock.key(VK_TAB) == Response::Changed && clock.focus().part == Part::Seconds &&
          clock.key(VK_SPACE) == Response::Changed && clock.digits() == L"11:59:00 PM", "clock controls");
    check(clock.key(VK_ESCAPE) == Response::Close && bar.digits() == L"23:59", "independent close intent");
    for (float s : {1.f, 1.25f, 1.5f, 2.f}) {
        const int w = int(320*s), height = int(280*s);
        auto f = surface(w, height, s);
        const auto at = [s](int x, int y) { return POINT{std::lround(s*x), std::lround(s*y)}; };
        check(popup.hit(f, {0, 0}) == Hit{} && popup.hit(f, {w, 10}) == Hit{} &&
              popup.click(f, at(241, 23)) == Response::Changed && popup.selection() == 2024y/March/29 &&
              popup.click(f, at(35, 23)) == Response::Changed && popup.selection() == popup.today(),
              "month buttons or transparent corner");
        check(popup.click(f, at(35, 78)) == Response::Changed && popup.selection() == 2024y/January/29 &&
              popup.click(f, at(80, 250)) == Response::Changed && popup.selection() == popup.today(), "grid/today");
        check(popup.click(f, at(213, 250)) == Response::PinCalendar &&
              popup.key(VK_TAB, true) == Response::Changed && popup.focus().part == Part::Pin &&
              !popup.name(popup.focus()).empty() && popup.key(VK_RETURN) == Response::PinCalendar &&
              popup.click(f, at(284, 26)) == Response::Close, "pin/close or accessibility");
        popup.key(VK_HOME);
        Pixels layer(size_t(w)*height, 0xaabbccdd);
        check(popup.paint(layer, f, true), "calendar raster");
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < w; ++x)
                check(f.contains({x, y}) == (layer[y*w+x] >> 24 >= 128), "alpha/hit mismatch");
        const auto before = layer;
        popup.key(VK_RIGHT);
        check(popup.paint(layer, f, true) && layer != before, "no visible selection change");
        popup.key(VK_HOME);
        check(popup.paint(layer, f, true) && layer == before, "ghost after month change");
        check(popup.paint(layer, f, true, vitra::theme::colors(), true) && layer != before &&
              layer[height/2*w + w/40] == 0, "glass underlay occluded");
        auto contrast = vitra::theme::resolve(1, false);
        contrast.contrast = true;
        check(popup.paint(layer, f, true, contrast, true) && layer[height/2*w + w/40] >> 24 == 255 &&
              layer != before, "contrast retained old glass");
        check(popup.paint(layer, f, true) && layer == before, "theme fallback retained old colors");
        f.confirmed = false;
        check(!popup.paint(layer, f, false) && popup.hit(f, at(35, 23)) == Hit{}, "pending workspace active");
        f.confirmed = true;
        f.geometry.area.top = f.geometry.panel.top + 1;
        check(!popup.paint(layer, f, true) && std::all_of(layer.begin(), layer.end(), [](auto p) { return !p; }) &&
              popup.hit(f, at(35, 23)) == Hit{}, "old workspace survived");
    }
}

// Reconstruct a confirmed negative-origin workspace using only the damage
// reported by the adapter. Old pixels, including the shadow margin, must be
// gone after moving the view, replacing the work area and finally closing.
void moveAndHide()
{
    using namespace vitra::e15;
    Host h;
    h.set(2024, 2, 29);
    TimeFeed feed(h);
    TimeView clock(feed, Role::Clock);
    clock.show(true);
    LayerTrace trace(Layer::Clock);
    auto f = surface(390, 240, 1.25f);
    const auto work = f.geometry.area;
    const int stride = work.right - work.left;
    Pixels canvas(size_t(stride)*(work.bottom - work.top)), tile(390*240);
    const auto erase = [&](RECT dirty) {
        RECT r{};
        if (!IntersectRect(&r, &dirty, &work)) return;
        for (auto y = r.top; y < r.bottom; ++y)
            std::fill_n(canvas.data() + (y - work.top)*stride + (r.left - work.left), r.right - r.left, 0u);
    };
    Context ctx{1, 1, 0, 0};
    for (int i = 0; i < 3; ++i) {
        if (i == 1) OffsetRect(&f.geometry.panel, 115, 30);
        if (i == 2) {
            ctx.topology++;
            f.geometry.area.left += 600;
            OffsetRect(&f.geometry.panel, 445, 250);
        }
        const auto look = resolve(ctx, Style::Theme, {}, {});
        const auto plan = trace.begin({ctx, f.geometry, look});
        check(plan.draw() && (i != 2 || plan.clearOld), "workspace replacement");
        erase(plan.dirty);
        check(clock.paint(tile, f, false, look.colors), "moving clock");
        const auto p = f.geometry.panel;
        Pixels reference(canvas.size());
        for (int y = 0; y < 240; ++y) {
            const auto offset = (p.top - work.top + y)*stride + (p.left - work.left);
            std::copy_n(tile.data() + y*390, 390, reference.data() + offset);
            std::copy_n(tile.data() + y*390, 390, canvas.data() + offset);
        }
        check(reference == canvas, "old clock survived move");
        check(trace.finish(plan.frame, ctx, i + 1, Outcome::Submitted)->submitted, "clock submission");
        // A sentinel stands in for the separate Lens shadow on this test canvas.
        canvas[(p.top - work.top - 1)*stride + (p.left - work.left)] = 1;
    }
    clock.show(false);
    erase(trace.cancel());
    check(std::all_of(canvas.begin(), canvas.end(), [](auto p) { return !p; }), "ghost after hide");
}

void cycle()
{
    Owner host;
    check(host.window != nullptr, "message-only owner");
    host.set(2024, 2, 29, 12, 30);
    TimeFeed feed(host);
    {
        TimeView clock(feed, Role::Clock), sibling(feed, Role::Clock), cal(feed, Role::Calendar);
        clock.show(true);
        cal.show(true);
        sibling.show(true);
        Pixels pixels(312*192);
        check(clock.paint(pixels, surface(312, 192), false), "clock raster");
        clock.show(false);
        clock.show(false);
        check(feed.subscriptions() == 2 && sibling.digits() == L"12:30", "sibling stopped");
        sibling.show(false);
        cal.show(false);
        check(!host.wake.token && !feed.subscriptions(), "suspend");
        clock.show(true);
        cal.show(true);
        sibling.show(true);
        check(feed.subscriptions() == 3, "resume");
        pixels.resize(320*280);
        check(cal.paint(pixels, surface(320, 280), false), "calendar raster");
    }
    check(!feed.subscriptions() && host.arms == host.killed && host.stops == 2 && host.ok,
          "unbalanced timer lifetime");
}

void verify()
{
    interact();
    moveAndHide();
    cycle();
    const auto resources = [](DWORD type) { return GetGuiResources(GetCurrentProcess(), type); };
    const auto gdi = resources(GR_GDIOBJECTS), user = resources(GR_USEROBJECTS);
    for (int i = 0; i < 100; ++i) cycle();
    const auto gdiEnd = resources(GR_GDIOBJECTS), userEnd = resources(GR_USEROBJECTS);
    std::printf("G1 cycles=100 clocks=200 calendars=100 timers=0 subscriptions=0 GDI=%lu->%lu USER=%lu->%lu\n",
                gdi, gdiEnd, user, userEnd);
    check(gdiEnd <= gdi && userEnd <= user, "GDI/USER growth");
}
} // namespace

int main()
{
    ULONG_PTR token{};
    Gdiplus::GdiplusStartupInput input;
    if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok) return 1;
    int result{};
    try { verify(); }
    catch (const std::exception& e) { std::fprintf(stderr, "%s\n", e.what()); result = 1; }
    Gdiplus::GdiplusShutdown(token);
    return result;
}
