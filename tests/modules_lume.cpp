// Exercise upstream geometry and frame pacing. No visible UI or capture.
#include "lume_dock.h"
#include "lume_frame_clock.h"
#include "lume_dock_spring.h"
#include "lume_island_shape.h"
#include "lume_snap_geometry.h"
#include <cstdio>
#include <stdexcept>

namespace {
void require(bool value, const char* reason)
{
    if (!value) throw std::runtime_error(reason);
}

void testClock()
{
    struct Target {
        HWND window{};
        ~Target() { if (window) DestroyWindow(window); }
    } target{CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr,
                             GetModuleHandleW(nullptr), nullptr)};
    require(target.window != nullptr, "missing private frame target");
    constexpr UINT tick = WM_APP + 48;
    lume::platform::windows::FrameClock clock;
    const auto next = [&] {
        MSG msg{};
        const auto until = GetTickCount64() + 3000;
        while (!PeekMessageW(&msg, target.window, tick, tick, PM_REMOVE)) {
            require(GetTickCount64() < until, "missing frame signal");
            Sleep(1);
        }
    };
    require(!clock.Running(), "started polling at rest");
    clock.Start(target.window, tick);
    next();
    Sleep(75);
    MSG extra{};
    require(!PeekMessageW(&extra, target.window, tick, tick, PM_REMOVE), "frame queue grew during a stall");
    clock.Consumed();
    next();
    clock.Pause();
    require(!clock.Running(), "frame clock stayed active");
    clock.Start(target.window, tick);
    next();
    clock.Pause();
    std::puts("Dock frame clock: coalescing, pause and restart passed");
}

void testIsland()
{
    using namespace lume::dynamic_island;
    require(IslandShapeScale(30, 1, 2) == 1 && IslandShapeScale(400, 1, 2) == 2, "island endpoints");
    require(std::abs(IslandShapeScale(199, 1, 2) - 1.5f) < 0.001f, "island midpoint");
    for (float mix : {0.f, .5f, 1.f}) {
        const auto dist = [mix](float x, float y) { return MorphShapeDistance(x, y, 240, 60, 30, mix); };
        require(dist(120, 30) < 0 && dist(120, -1) > 0 && dist(120, 61) > 0, "shape boundary");
        require(std::abs(dist(9, 8) - dist(231, 8)) < .001f, "asymmetric island");
        const float scaled = MorphShapeDistance(18, 16, 480, 120, 60, mix, 2);
        require(std::abs(scaled - 2 * dist(9, 8)) < .001f, "DPI-dependent hit test");
    }
}

void testSnap()
{
    using namespace lume::widget;
    struct Rect { float x, y, width, height; };
    const Rect work{-1000, -400, 1000, 800};
    const std::vector<Rect> targets{{-500, 0, 100, 100}};
    SnapState state;
    const auto spacing = SnapSpacing(144);
    require(spacing == 12 && SnapSpacing(0) == 8, "spacing");
    const auto move = [&](float x) {
        return ResolveWidgetMove(Rect{x, 4, 100, 100}, targets, work, state, spacing);
    };
    const auto attached = move(-609);
    require(attached.x == -612 && attached.y == 0, "adjacent and aligned snap");
    require(move(-602).x == -612 && move(-598).x == -598, "sticky release");
    require(move(-994).x == -1000 && state.horizontal.target == -1, "work area snap");
    const auto resize = DetectWidgetResize(Rect{-611, 0, 100, 100}, 2, targets, spacing);
    require(resize.horizontal.active && resize.horizontal.edge == 2 && !resize.vertical.active,
            "resize must respect edge mask");
}

void testSpring()
{
    using namespace lume::platform::windows;
    DockSpring whole, split;
    whole.Step(1, .04f, MagnifyOmega, MagnifyZeta, .0001f, false);
    for (int i = 0; i < 4; ++i) split.Step(1, .01f, MagnifyOmega, MagnifyZeta, .0001f, false);
    require(std::abs(whole.value - split.value) < .0001f, "frame-rate dependent spring");
    require(!split.Step(0, .01f, SlideOmega, SlideZeta, .001f, true) &&
            split.value == 0 && split.velocity == 0, "reduced motion");
}

void testDock()
{
    using namespace vitra::lume_dock;
    const Screen screens[]{{{0, 0, 1600, 900}, {0, 0, 1600, 860}},
                           {{-1600, -50, 0, 850}, {-1560, -50, 0, 850}}};
    DockSummonEdge trigger;
    trigger.Reset(std::nullopt, screens, Edge::Bottom);
    require(!trigger.Move({10, 859}, screens, Edge::Bottom), "unintentional entry on startup");
    require(!trigger.Move({10, 860}, screens, Edge::Bottom), "reserved taskbar");
    require(trigger.Move({10, 856}, screens, Edge::Bottom) == 0u &&
            !trigger.Move({10, 858}, screens, Edge::Bottom), "one notification per entry");
    require(!trigger.Move({-120, 848}, screens, Edge::Bottom) &&
            trigger.Move({-120, 849}, screens, Edge::Bottom) == 1u, "secondary edge");
    require(!trigger.AtEdge({-1580, -50}, screens[1], Edge::Top) &&
            trigger.AtEdge({-1560, 30}, screens[1], Edge::Left), "side reservation");
    const RECT anchor{-140, 400, -20, 460};
    const auto area = SpaceInsideDock(screens[1].work, anchor, Edge::Bottom, 8);
    const auto p = DockPopupOrigin(area, anchor, Edge::Bottom, 300, 200);
    require(p.x == -300 && p.y == 192, "popup did not fit above Dock");
    require(SpaceInsideDock(area, anchor, Edge::Top, 8).top == area.bottom, "collapsed area");
    require(SpaceInsideDock(area, anchor, Edge::Left, 8).left == -12 &&
            SpaceInsideDock(area, anchor, Edge::Right, 8).right == -148, "popup side gap");
}
} // namespace

int main()
{
    try {
        testIsland();
        testSnap();
        testSpring();
        testDock();
        testClock();
        std::puts("Lume modules: island, snapping, spring, popup and summon edge passed");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Lume modules: %s\n", e.what());
        return 1;
    }
}
