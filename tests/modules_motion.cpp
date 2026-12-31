// MacDock e625164 src/dock/motion.rs convergence and sweep tests adapted
// for Vitra's shared rectangles and Win32 geometry, 2026-12-31.
// Copyright (c) 2026 Jayson Christopher Lim, MIT.
#include "hover_motion.h"
#include "atrium/panel_capture_bounds.h"
#include "atrium/touch_gestures.h"

#include <cstdio>
#include <stdexcept>

namespace {
using namespace vitra::motion;

void require(bool ok, const char* reason)
{
    if (!ok) throw std::runtime_error(reason);
}

void geometry()
{
    for (const auto curve : {Curve::MacDock, Curve::Atrium}) {
        for (const double dpi : {1., 1.25, 1.5, 2.}) {
            const Grid grid{-320 * dpi, 80 * dpi, 48 * dpi, 62 * dpi, 1.55, curve};
            HoverRow row;
            for (int i = 0; i < 7; ++i) {
                const double x = grid.firstCenter + grid.pitch * i;
                require(!row.advance(grid, 7, x, .016, true), "reduced motion needs another frame");
                const auto tile = row.tiles()[i];
                require(tile.size > grid.size * 1.5 && std::abs(tile.left + tile.size / 2 - x) < 1e-8,
                        "focused icon moved away from pointer");
                require(row.hit(x, tile.top + 1) == i && row.hit(x, grid.bottom) == -1, "expanded icon hit test");
                if (i == 6) continue;
                require(!row.advance(grid, 7, x + grid.pitch / 2, .016, true), "midpoint failed to settle");
                const auto left = row.tiles()[i], right = row.tiles()[i + 1];
                require(left.size > grid.size && std::abs(left.size - right.size) < 1e-8, "gap asymmetry");
                require(left.left + left.size < right.left && row.hit(left.left + left.size + 1, left.top + 2) == -1,
                        "adjacent icons overlap");
            }
            require(!row.advance(grid, 7, grid.firstCenter, .016, false, true) &&
                    row.tiles()[6].size == grid.size, "drag did not restore grid");
            require(!row.advance(grid, 41, 0, .016, true) && row.tiles().empty() && row.hit(0, 0) == -1,
                    "oversized row retained stale icons");
        }
    }
}

void animation()
{
    const Grid grid{0, 70, 40, 50, 1.54};
    const auto sample = [&](int hz) {
        HoverRow row;
        row.advance(grid, 7, 10, 0, true);
        for (int i = 1; i <= hz / 2; ++i)
            row.advance(grid, 7, 10 + 480. * i / hz, 1. / hz, false);
        const double peak = row.tiles()[5].size / grid.size;
        require(peak > 1.4 && peak <= grid.magnification, "sweep did not reach hovered icon");
        for (int i = 0; i < hz; ++i)
            row.advance(grid, 7, std::nullopt, 1. / hz, false);
        require(!row.advance(grid, 7, std::nullopt, 1. / hz, false), "animation never stopped");
        for (const auto& tile : row.tiles()) require(tile.size == grid.size, "stale icon scale");
        return peak;
    };
    const double reference = sample(240);
    for (const int hz : {30, 60, 120, 144, 160})
        require(std::abs(sample(hz) - reference) < .002, "frame rate changed sweep response");

    const double forward = vitra::motion::detail::swept(grid, 180, -360);
    const double backward = vitra::motion::detail::swept(grid, -180, 360);
    require(forward > .3 && std::abs(forward - backward) < 1e-8, "swept path missed a slot");
    HoverRow row;
    row.advance(grid, 7, 80, 0, true);
    const double before = row.tiles()[3].size;
    row.advance(grid, 7, 220, .004, false);
    require(row.tiles()[3].size > before, "fast swipe skipped intermediate icon");
    for (int i = 0; i < 24; ++i)
        row.advance(grid, 7, i % 2 == 0 ? 80 : 220, i % 2 == 0 ? .006 : .021, false);
    for (const auto& tile : row.tiles())
        require(tile.size >= grid.size && tile.size <= grid.size * grid.magnification, "reversal overshoot");
    require(!row.advance(grid, 7, 150, 0, true) && row.tiles()[3].size == grid.size * grid.magnification,
            "reduced motion kept old velocity");
}

void tracking()
{
    // MacDock motion.rs: shared_wave_keeps_speed_on_uneven_frames.
    for (double speed : {-1600., 480., 1600.}) {
        vitra::motion::detail::Scale center{0, 0};
        double previous = 0;
        for (int i = 0; i < 120; ++i) {
            const double dt = i % 2 ? .006 : .021;
            const double goal = previous + speed * dt;
            center.track(previous, goal, dt);
            if (i > 20) require(std::abs(center.velocity - speed) < .01, "uneven vblanks changed wave speed");
            previous = goal;
        }
        for (int i = 0; i < 40; ++i) center.track(previous, previous, .01);
        require(center.velocity == 0 && center.value == previous, "wave centre did not settle");
    }

    const Grid grid{47, 64, 44, 62, 60. / 44., Curve::MacDock, true};
    HoverRow row;
    for (int i = 0; i < 60; ++i)
        row.advance(grid, 16, 47 + 10 * i, 1. / 160, false);
    require(row.deferLabel(), "rapid sweep failed to defer labels");
    for (int i = 0; i < 80; ++i)
        row.advance(grid, 16, 637, 1. / 160, false);
    require(!row.deferLabel() && !row.advance(grid, 16, 637, 1. / 160, false), "label or clock stuck at rest");
    for (int i = 0; i < 10; ++i)
        row.advance(grid, 16, 637 - 10 * i, 1. / 160, false);
    require(row.deferLabel(), "reversal lost wave speed");
    row.advance(grid, 16, 460, .35, false);
    require(!row.deferLabel(), "replayed stale motion after stall");
    require(!row.advance(grid, 16, 140, .01, true) && !row.deferLabel(), "reduced motion delayed label");
}

void touch()
{
    using namespace atrium;
    TouchGestureDetector gesture;
    gesture.Down(1, {30, 80}, 100);
    gesture.Down(2, {100, 100}, 101);
    require(gesture.Id() == 1 && !gesture.TriggerLongPress(649) && gesture.TriggerLongPress(650) &&
            gesture.Up(1, {30, 80}, 651) == TouchGesture::None, "hold also clicked");
    gesture.Down(1, {30, 80}, 1000);
    require(gesture.Up(1, {32, 81}, 1100) == TouchGesture::Tap, "missed tap");
    gesture.Down(1, {30, 80}, 1200);
    gesture.Cancel();
    require(gesture.Up(1, {30, 80}, 1300) == TouchGesture::None, "cancelled tap");
    TouchPanTracker pan;
    pan.Down(3, {30, 110});
    require(pan.Move(3, {30, 82}, 2, 1400) == 0 && pan.Move(3, {30, 54}, 2, 1500) == 1,
            "DPI scroll step");
    pan.Up(3);
    require(pan.ShouldSuppressClick(1600) && !pan.ShouldSuppressClick(1900), "scroll generated click");
    require(IsTouchSynthesizedMouse(0xFF515780u) && !IsTouchSynthesizedMouse(0) &&
            ClassifyTaskbarPointer(WM_POINTERUPDATE, PT_PEN, false, false, false, false) ==
                TaskbarPointerRoute::ClearTouchAndPassToMouse, "synthesized mouse or pen routing");
}

void crop()
{
    const RECT monitor{-1920, -180, 0, 900};
    const std::vector<RECT> panels{{-1930, -190, -1750, -100}, {-900, 650, -800, 690}, {10, 0, 400, 50}};
    const auto bounds = atrium::ComputeSecondaryCopyBounds(panels, monitor, 16, 64);
    require(bounds.left == monitor.left && bounds.top == monitor.top && bounds.right == -720 &&
            bounds.bottom == 770 && atrium::CopyBoundsCoverPanels(bounds, panels, monitor, 16),
            "capture crop misaligned with negative monitor");
    const auto narrow = atrium::ComputeSecondaryCopyBounds(panels, monitor, 16, 63);
    require(!atrium::CopyBoundsCoverPanels(narrow, panels, monitor, 16), "alignment margin lost");
}
} // namespace

int main()
{
    try {
        geometry();
        animation();
        tracking();
        touch();
        crop();
        std::puts("Dock motion modules: continuous zoom, hit testing, touch and capture bounds passed");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
