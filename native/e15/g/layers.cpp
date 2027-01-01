#include "layers.h"
#include <tuple>

namespace vitra::e15::g {
namespace {
bool sameGeometry(const Geometry& a, const Geometry& b)
{
    return EqualRect(&a.area, &b.area) && EqualRect(&a.panel, &b.panel) && a.scale == b.scale &&
           a.radiusDip == b.radiusDip && a.workScale == b.workScale && a.dock == b.dock && a.dockEdge == b.dockEdge;
}

auto palette(const theme::Colors& c)
{
    return std::tie(c.panel, c.card, c.text, c.secondary, c.muted, c.track, c.outline, c.divider,
                    c.accent, c.selection, c.press, c.destructive, c.dim, c.contrast);
}

auto optics(const VgCmd& p)
{
    return std::tie(p.size, p.preset, p.transparency, p.blur, p.refraction, p.highlight,
                    p.dispersion, p.radius, p.edge, p.shadow, p.tint_rgb);
}

bool sameLook(const Appearance& a, const Appearance& b)
{
    return a.material == b.material && palette(a.colors) == palette(b.colors) &&
           (a.material == Material::Solid || optics(a.params) == optics(b.params));
}
} // namespace

Appearance resolve(Context current, Style style, VgCmd shared, Backdrop live)
{
    Appearance result{theme::colors()};
    if (result.colors.contrast) return result;
    if (style == Style::Solid) {
        result.colors = theme::forPanel(result.colors.card);
        return result;
    }
    if ((style != Style::Theme && style != Style::Glass) || !current.screen || current != live.source ||
        !live.allowed || !live.excluded || !live.seeded || !live.coversView ||
        shared.size != sizeof(VgCmd) || shared.epoch != current.epoch || shared.preset > VG_FROST ||
        shared.op < VG_SYNC || shared.op > VG_RETRY || (shared.flags & (VG_PAUSE | VG_HIDE | VG_DEMO)) ||
        (shared.op == VG_SYNC && !(shared.flags & VG_ALLOW))) return result;
    for (float v : {shared.transparency, shared.blur, shared.refraction, shared.highlight,
                    shared.dispersion, shared.radius, shared.edge, shared.shadow})
        if (!std::isfinite(v)) return result;
    // Same projection as Desktop::renderView. mapMaterial remains in Lens.
    shared.tint_rgb = theme::glassTint(shared.tint_rgb);
    result.material = shared.preset == VG_FROST ? Material::Frost : Material::Clear;
    result.params = shared;
    return result;
}

CaptureArea region(const Geometry& geometry, SIZE extent, bool dockStrip)
{
    auto area = captureArea(geometry, extent);
    if (!dockStrip) area.storage = area.view;
    return area;
}

Plan LayerTrace::begin(const LayerState& target, CopyResult copy, Reason extra, bool command)
{
    const auto& context = target.context;
    const bool replaced = pending.context.screen != context.screen || pending.context.topology != context.topology ||
                          pending.context.epoch != context.epoch;
    const bool solid = target.look.material == Material::Solid;
    if (replaced || (solid && pending.look.material != Material::Solid)) retry = Reason::Idle;
    Reason reasons = extra | retry;
    if (!shown || replaced) reasons = reasons | Reason::Initial;
    if (shown) {
        if (!sameGeometry(shown->geometry, target.geometry)) reasons = reasons | Reason::Geometry;
        if (!sameLook(shown->look, target.look)) reasons = reasons | Reason::Material;
        if (shown->dataVersion != target.dataVersion) reasons = reasons | Reason::Data;
    }
    if (copy.redraw && !solid) reasons = reasons | Reason::Damage;
    // Even equal visuals may carry a new command needing a real receipt.
    if (command) reasons = reasons | Reason::Refresh;
    bytes = copy.pixels * 4;
    pending = target;
    active = {++serial, reasons};
    if (active.draw()) {
        active.dirty = surfaceBounds(target.geometry);
        if (shown) {
            const auto old = surfaceBounds(shown->geometry);
            UnionRect(&active.dirty, &active.dirty, &old);
            active.clearOld = replaced || (solid && shown->look.material != Material::Solid);
        }
    }
    return active;
}

std::optional<FrameSample> LayerTrace::finish(std::uint64_t frame, Context current, std::uint64_t timeUs,
                                              Outcome outcome)
{
    if (!frame || active.frame != frame) return {};
    if (current != pending.context) {
        cancel();
        return {};
    }
    const auto plan = active;
    active = {};
    const bool submitted = plan.draw() && outcome == Outcome::Submitted;
    retry = Reason::Idle;
    if (submitted) shown = pending;
    else if (plan.draw() && outcome == Outcome::Busy) retry = plan.reasons | Reason::Retry;
    else if (plan.draw()) shown.reset(); // hard failure: I hides and resolves solid
    return FrameSample{frame, timeUs, layer, plan.reasons, bytes, submitted};
}

RECT LayerTrace::cancel()
{
    RECT bounds{};
    if (shown) bounds = surfaceBounds(shown->geometry);
    if (active.draw()) UnionRect(&bounds, &bounds, &active.dirty);
    shown.reset();
    active = {};
    pending = {};
    retry = Reason::Idle;
    return bounds;
}
} // namespace vitra::e15::g
