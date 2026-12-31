// Compile exactly one entry header per executable. No PCH or Vitra headers.
// Report the failing line even in optimized builds.
#define CHECK(test) do { if (!(test)) return __LINE__; } while (false)

#if defined(PROBE_MOTION)
#include "motion.h"
int main() {
    using namespace atrium::motion;
    const auto direct = Approach(0, 1, 32, 20);
    CHECK(std::abs(Approach(Approach(0, 1, 16, 20), 1, 16, 20) - direct) < 1e-5f);
    float x{}, v{};
    for (int i = 0; i < 240; ++i) kSmooth.Step(x, v, 1.f, 1.f / 120);
    CHECK(Spring::AtRest(x, v, 1.f));
}
#elif defined(PROBE_EDGE)
#include "bar_edge.h"
int main() {
    using namespace atrium;
    BarPlacement p;
    p.monitor = {-1920, 0, 0, 1080};
    p.work = {-1920, 0, 0, 1032};
    p.anchorToMonitor = false;
    p.winW = 464;
    p.winH = p.barH = 80;
    p.margin = 12;
    auto r = PlaceBarWindow(p);
    CHECK(r.left == -1192 && r.right == -728 && r.bottom == 1020);
    CHECK(WorkHoldsTaskbarEdge({-1920, 1032, 0, 1080}, p.monitor, p.work));
    CHECK(!TaskbarEdgeOnMonitor({-1920, 1078, 0, 1080}, p.monitor));
    for (auto edge : {BarEdge::Bottom, BarEdge::Top, BarEdge::Left, BarEdge::Right}) {
        EdgeFrame frame(edge, p.work);
        const auto a = frame.ToArea(frame.FromArea(POINT{-321, 34}));
        CHECK(a.x == -321 && a.y == 34);
    }
}
#elif defined(PROBE_IMAGE)
#include "icon_image.h"
int main() {
    using atrium::IconImage;
    CHECK(IconImage::FromBgra(2, 2, {0, 0, 0, 255}).Empty());
    auto a = IconImage::FromBgra(1, 1, {0, 0, 0, 255});
    auto b = a;
    CHECK(a.ByteSize() == 4 && b.Data() == a.Data());
}
#elif defined(PROBE_CACHE)
#include "shell/app_icon_cache.h"
int main() {
    using namespace atrium;
    AppIconCache cache;
    IconKey a{L"app", 48}, b{L"app", 96}, out;
    CHECK(cache.QueueIcon(a, IconJobTier::Prefetch, 1));
    CHECK(!cache.QueueIcon(a, IconJobTier::Prefetch, 2));
    CHECK(cache.QueueIcon(b, IconJobTier::Visible, 3));
    CHECK(cache.PopNextJob(out) && out == b);
    cache.activeJob.reset();
    CHECK(cache.PopNextJob(out) && out == a);
    cache.activeJob.reset();
    cache.InsertIcon(a, IconImage(1, 1, {0, 0, 0, 255}));
    cache.SetVisible(0, {a});
    auto none = [](const auto&) { return false; };
    cache.Prune(true, true, none);
    CHECK(cache.cacheBytes == 4);
    cache.SetVisible(0, {});
    cache.Prune(true, true, none);
    CHECK(cache.cacheBytes == 0);
}
#elif defined(PROBE_SCROLL)
#include "ui/list_scroll.h"
int main() {
    atrium::ListScroll list;
    list.Fit(500, 150);
    list.Reveal(450, 500);
    CHECK(list.Scrolls() && list.Offset() == 350);
    CHECK(list.Wheel(120, 36, 10));
    for (int i = 1; i <= 120; ++i) list.Step(10 + 16 * i);
    CHECK(list.Offset() == 314);
    list.Fit(80, 150);
    CHECK(!list.Scrolls() && list.Offset() == 0);
}
#elif defined(PROBE_CROP)
#include "render/panel_capture_bounds.h"
int main() {
    using namespace atrium;
    const RECT screen{-1920, 0, 0, 1080};
    const std::vector<RECT> boxes{{-1900, 900, -1400, 1000}};
    auto bounds = ComputeSecondaryCopyBounds(boxes, screen, 16, 64);
    CHECK(bounds.left == screen.left && bounds.bottom == screen.bottom);
    CHECK(CopyBoundsCoverPanels(bounds, boxes, screen, 16));
    CHECK(!CopyBoundsCoverPanels(boxes[0], boxes, screen, 16));
}
#elif defined(PROBE_TOUCH)
#include "ui/touch_gestures.h"
int main() {
    using namespace atrium;
    TouchGestureDetector detector;
    detector.Down(1, {20, 20}, 100);
    CHECK(detector.Up(1, {21, 20}, 140) == TouchGesture::Tap);
    detector.Down(2, {20, 20}, 160);
    detector.Cancel();
    CHECK(detector.Up(2, {20, 20}, 170) == TouchGesture::None);
}
#elif defined(PROBE_POLICY)
#include "render/capture_policy.h"
int main() {
    using atrium::CapturePolicy;
    CHECK(CapturePolicy::RenderRetryDelayMs(1) < CapturePolicy::RenderRetryDelayMs(2));
    CHECK(CapturePolicy::RenderRetryDelayMs(100) == 30000);
}
#elif defined(PROBE_SPRING)
#include "platform/windows/dock/dock_spring.h"
int main() {
    lume::platform::windows::DockSpring spring;
    CHECK(spring.Step(1, .016f, 24, .68f, .001f, false));
    CHECK(!spring.Step(0, .016f, 24, .68f, .001f, true));
    CHECK(spring.value == 0 && spring.velocity == 0);
}
#elif defined(PROBE_SHAPE)
#include "core/dynamic_island/island_shape.h"
int main() {
    using namespace lume::dynamic_island;
    for (float mix : {0.f, .5f, 1.f}) {
        CHECK(MorphShapeDistance(60, 17, 120, 34, 17, mix) < 0);
        CHECK(MorphShapeDistance(-10, 17, 120, 34, 17, mix) > 0);
    }
}
#elif defined(PROBE_SNAP)
#include "core/widget/snap_geometry.h"
int main() {
    using namespace lume::widget;
    CHECK(SnapSpacing(144) == 12);
    struct Box { float x, y, width, height; };
    SnapState state;
    const Box widget{5, 6, 30, 40}, area{0, 0, 500, 500};
    const auto moved = ResolveWidgetMove(widget, {}, area, state);
    CHECK(moved.x == 0 && moved.y == 0);
}
#else
#error Select one module to probe
#endif
