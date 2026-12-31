// Synthetic widget coordinates, wall time and counter snapshots.
#include "zen_metrics.h"
#include "zen_widget.h"
#include <cstdio>
#include <stdexcept>

namespace {
using namespace vitra::zen;

void require(bool value, const char* reason)
{
    if (!value) throw std::runtime_error(reason);
}

void testPosition()
{
    const auto pos = storeCenter({-1440, 40}, {-1920, -200, 0, 840}, 144);
    require(pos.x == 320 && pos.y == 160, "work-area offset");
    const auto moved = restoreCenter(pos, {20, 10, 1920, 1000}, 192);
    require(moved && moved->x == 660 && moved->y == 330, "DPI change");
    const auto clipped = restoreCenter(pos, {-320, 40, -120, 64}, 0);
    require(clipped && clipped->x == -140 && clipped->y == 52, "grab margin on narrow monitor");
    require(!restoreCenter(pos, {}, 96), "empty work area");
}

void testResize()
{
    const RECT rc{0, 0, 200, 100};
    require(hitCorner(rc, {0, 0}) == Corner::TopLeft && hitCorner(rc, {199, 99}) == Corner::BottomRight &&
            hitCorner(rc, {199, 0}) == Corner::TopRight && hitCorner(rc, {0, 99}) == Corner::BottomLeft,
            "corner mapping");
    require(!hitCorner(rc, {-1, 0}) && !hitCorner(rc, {200, 100}) && !hitCorner(rc, {100, 50}),
            "hit outside handle");
    const CornerDrag drag(rc, Corner::TopLeft, {0, 0}, 100);
    const auto twice = drag.move({-200, -100});
    require(twice.percent == 200 && twice.center.x == 0 && twice.center.y == 0, "fixed opposite corner");
    require(drag.move({200, 100}).percent == 20 && drag.move({-1800, -900}).percent == 800,
            "resize limits");
    const auto original = drag.move({0, 0});
    require(original.percent == 100 && original.center.x == 100 && original.center.y == 50,
            "round-trip drift");
}

void testMetrics()
{
    NetworkRate traffic;
    require(!traffic.sample({1000, 0, 0}) && !traffic.sample({1100, 200, 200}) &&
            !traffic.sample({900, 1, 1}), "premature rate");
    const auto rates = traffic.sample({1500, 300, 250});
    require(rates && rates->downBytesPerSecond == 600 && rates->upBytesPerSecond == 500,
            "ignored samples changed baseline");
    require(!traffic.sample({2000, 1, 1}), "traffic rollback");
    const auto restarted = traffic.sample({3000, 3, 7});
    require(restarted && restarted->downBytesPerSecond == 2 && restarted->upBytesPerSecond == 6,
            "traffic rebaseline");
    CpuUsage cpu;
    require(!cpu.sample({10, 20, 30}) && cpu.sample({20, 40, 50}) == 75.0, "CPU usage");
    require(!cpu.sample({1, 2, 3}) && !cpu.sample({1, 2, 3}) &&
            cpu.sample({3, 4, 3}) == 0.0, "CPU reset and idle");
}

void testCadence()
{
    require(!nextRefreshMs(31, 500, false, true, false), "hidden widgets requested a timer");
    require(nextRefreshMs(31, 500, true, false, false) == 28520u, "minute boundary");
    require(nextRefreshMs(31, 500, true, true, false) == 520u, "second boundary");
    require(nextRefreshMs(31, 500, false, true, true) == 1520u, "resources only");
    require(nextRefreshMs(59, 999, true, false, true) == 21u, "minute transition");
    require(!nextRefreshMs(60, 0, true, false, false), "invalid time");
}
} // namespace

int main()
{
    try {
        testPosition();
        testResize();
        testMetrics();
        testCadence();
        std::puts("ZenDesktop modules: placement, corner resize, metrics and refresh cadence passed");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "ZenDesktop modules: %s\n", e.what());
        return 1;
    }
}
