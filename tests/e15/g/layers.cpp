#include "fixture.h"
#include "e15/g/layers.h"
#include "e15/g/timing.h"
#include <limits>

namespace {
using namespace vitra;
using namespace vitra::e15;
using namespace fixture;
constexpr Context current{1, 2, 3, 4};
constexpr VgCmd shared{sizeof(VgCmd), VG_SYNC, 8, 4, VG_ALLOW, VG_CLEAR,
                       .895f, .045f, 19.f, .84f, .17f, 27.f, 21.f, .5f, 0xadd6ff};
constexpr Backdrop live{current, true, true, true, true};

void redraw()
{
    auto face = surface(320, 280, 1.f);
    LayerTrace trace(Layer::Glass);
    LayerState state{current, face.geometry, resolve(current, Style::Theme, shared, live)};
    auto plan = trace.begin(state);
    check(plan.reasons == Reason::Initial, "no initial draw");
    const auto first = trace.finish(plan.frame, current, 10, Outcome::Submitted);
    check(first && first->submitted && !trace.finish(plan.frame, current, 11, Outcome::Submitted), "first receipt");
    plan = trace.begin(state, {41, false});
    const auto outside = trace.finish(plan.frame, current, 20, Outcome::Skipped);
    check(!plan.draw() && outside && !outside->submitted && outside->copiedBytes == 164 &&
          follows(*first, *outside), "copy-only");
    plan = trace.begin(state, {99, true});
    const auto busy = trace.finish(plan.frame, current, 30, Outcome::Busy);
    check(busy && busy->reasons == Reason::Damage && !busy->submitted && busy->copiedBytes == 396,
          "busy acknowledged");
    OffsetRect(&state.geometry.panel, 50, 10);
    const auto old = surfaceBounds(face.geometry);
    state.look.params.blur = .6f;
    state.look.params.seq++;
    plan = trace.begin(state, {}, Reason::Idle, true);
    check(plan.reasons == (Reason::Retry | Reason::Damage | Reason::Geometry | Reason::Material | Reason::Refresh) &&
          plan.dirty.left == old.left && plan.dirty.right == old.right + 50, "lost pending damage or shadow");
    check(trace.finish(plan.frame, current, 40, Outcome::Busy).has_value(), "busy twice");
    state.look.params.seq++;
    OffsetRect(&state.geometry.panel, 60, 0);
    plan = trace.begin(state, {}, Reason::Idle, true);
    check(plan.dirty.right == old.right + 110, "obsolete target");
    const auto done = trace.finish(plan.frame, current, 50, Outcome::Submitted);
    check(done && done->submitted && !done->copiedBytes && follows(*busy, *done), "retry double counted cache");
    plan = trace.begin(state, {}, Reason::Idle, true);
    check(plan.reasons == Reason::Refresh, "equal command suppressed");
    trace.finish(plan.frame, current, 60, Outcome::Submitted);
    plan = trace.begin(state);
    check(!plan.draw() && !trace.finish(plan.frame, current, 70, Outcome::Skipped)->submitted, "idle repaint");
    state.look = resolve(current, Style::Glass, shared, {});
    plan = trace.begin(state);
    check(plan.clearOld && plan.reasons == Reason::Material, "revoked layer retained");
    trace.finish(plan.frame, current, 80, Outcome::Failed);
    plan = trace.begin(state);
    check(plan.reasons == Reason::Initial, "retry hard failure as glass");
    auto stale = current;
    ++stale.epoch;
    check(!trace.finish(plan.frame, stale, 90, Outcome::Submitted) &&
          !trace.finish(plan.frame, current, 91, Outcome::Submitted), "accepted late source");
    for (const auto layer : {Layer::Clock, Layer::Calendar, Layer::TopBar, Layer::Icons, Layer::Panel}) {
        LayerTrace view(layer);
        plan = view.begin(state);
        const auto initial = view.finish(plan.frame, current, 1, Outcome::Submitted);
        check(initial && initial->layer == layer, "merged layers");
        state.dataVersion++;
        plan = view.begin(state, {}, Reason::Animation);
        check(plan.reasons == (Reason::Animation | Reason::Data), "missing layer reason");
        const auto erase = view.cancel();
        check(!IsRectEmpty(&erase) && !view.finish(plan.frame, current, 2, Outcome::Submitted), "hidden late frame");
    }
}

void appearance()
{
    const auto normal = resolve(current, Style::Theme, shared, live);
    check(normal.material == Material::Clear && normal.params.tint_rgb == shared.tint_rgb, "light optics");
    const auto fallback = [](Backdrop b, VgCmd p = shared) {
        const auto a = resolve(current, Style::Glass, p, b);
        check(a.material == Material::Solid && !a.params.size && a.colors.panel == theme::colors().panel,
              "invalid background exposed");
    };
    auto b = live; b.allowed = false; fallback(b);
    b = live; b.excluded = false; fallback(b);
    b = live; b.seeded = false; fallback(b);
    b = live; b.coversView = false; fallback(b);
    b = live; ++b.source.epoch; fallback(b);
    b = live; ++b.source.topology; fallback(b);
    b = live; ++b.source.screen; fallback(b);
    auto p = shared; p.flags |= VG_DEMO; fallback(live, p);
    p = shared; p.radius = std::numeric_limits<float>::quiet_NaN(); fallback(live, p);
    p = shared; p.epoch++; fallback(live, p);
    theme::current = theme::resolve(1, false);
    const auto solid = resolve(current, Style::Solid, shared, live);
    check(solid.material == Material::Solid && solid.colors.panel != theme::colors().panel, "solid preference lost");
    p = shared; p.preset = VG_FROST;
    const auto dark = resolve(current, Style::Glass, p, live);
    check(dark.material == Material::Frost && dark.params.tint_rgb == theme::glassTint(p.tint_rgb) &&
          shared.tint_rgb != dark.params.tint_rgb && dark.colors.dim, "dark theme override");
    theme::current.contrast = true;
    fallback(live);
    theme::current = theme::resolve(0, false);
}

void timing()
{
    CpuTimes cpu;
    cpu.record(Stage::Draw, 40, 73);
    cpu.record(Stage::Wait, 98, 0);
    check(cpu.measured[Stage::Draw] == 33. && !cpu.measured[Stage::Upload] && !cpu.measured[Stage::Wait],
          "missing CPU time treated as zero");
    check(elapsedGpuUs(5, 25, {10000000, FALSE}) == 2. &&
          !elapsedGpuUs(5, 25, {10000000, TRUE}) && !elapsedGpuUs(30, 25, {10000000, FALSE}) &&
          !elapsedGpuUs(5, 25, {}), "disjoint or wrapped GPU timing accepted");
    GpuTimer disabled;
    check(!disabled.start(1) && !disabled.poll(), "observer should default off");
}
} // namespace

int main()
try {
    redraw();
    appearance();
    timing();
    std::puts("G2 layer causes, busy replay, material fallback and timestamp validity passed");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
