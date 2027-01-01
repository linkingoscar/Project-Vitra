#include "editor.h"
#include <utility>

namespace vitra::e15::r {
namespace {
double width(const Area& a) { return (a.work.right - a.work.left) * 96.0 / a.dpi; }
double height(const Area& a) { return (a.work.bottom - a.work.top) * 96.0 / a.dpi; }

// A rounded-up float at the right/bottom edge must still pass I7's
// double-precision DIP check (e.g. 1919 physical pixels at 125%).
float bounded(double value, double limit)
{
    const float v = float(std::clamp(value, 0., limit));
    return v > limit ? std::nextafter(v, 0.f) : v;
}

bool defaults(Placement& p, const Area& a, size_t slot)
{
    const double w = p.kind == Surface::Clock ? 312. : 320.;
    const double h = p.kind == Surface::Clock ? 192. : 280.;
    const double factor = std::min({1., width(a) / w, height(a) / h});
    if (factor < .5) return false;
    const double offset = 24. * (1 + slot % 8);
    p.width = bounded(w * factor, width(a));
    p.height = bounded(h * factor, height(a));
    p.x = bounded(offset, width(a) - p.width);
    p.y = bounded(offset, height(a) - p.height);
    p.style = Style::Theme;
    p.visible = true;
    return true;
}

const Placement* lookup(Items items, uint64_t id)
{
    for (const auto& item : items)
        if (item.id == id) return &item;
    return nullptr;
}

struct Box { float x, y, width, height; };
Box box(RECT r)
{
    return {float(r.left), float(r.top), float(r.right - r.left), float(r.bottom - r.top)};
}
} // namespace

RECT Area::pixels(const Placement& p) const
{
    const double factor = dpi / 96.;
    return {work.left + std::lround(p.x * factor), work.top + std::lround(p.y * factor),
            work.left + std::lround((double(p.x) + p.width) * factor),
            work.top + std::lround((double(p.y) + p.height) * factor)};
}

bool Area::contains(const Placement& p) const
{
    if (key != p.screen || !fits(p, width(*this), height(*this))) return false;
    const auto rect = pixels(p);
    return !IsRectEmpty(&rect);
}

const Area* Editor::area(uint64_t screen) const
{
    for (const auto& a : screens)
        if (a.key == screen) return &a;
    return nullptr;
}

const Placement* Editor::find(uint64_t id) const { return lookup(pending, id); }

Result Editor::load(Context context, const dock::DisplayTopology& scan, Items items, uint32_t version)
{
    if (writing) return Result::Blocked;
    // A delayed scan must not even cancel a newer in-flight gesture.
    if (context.topology != scan.revision || (ready && (context.topology < base.topology ||
        context.revision < base.revision || context.epoch < base.epoch))) return Result::Stale;
    // The caller can pass saved() here when only the topology has changed.
    if (!validLayout(items, version)) {
        invalidate();
        return Result::Invalid;
    }
    Layout next(items.begin(), items.end());
    invalidate();
    for (const auto& m : scan.matches) {
        const auto& s = m.screen;
        const auto w = s.work;
        if (!s.key || !s.handle || scan.resolve(0, s.key) != s.handle ||
            m.identity != dock::ScreenIdentity::Unique || !s.dpi || s.dpi > 960 ||
            IsRectEmpty(&w) || w.left < -1000000 || w.top < -1000000 ||
            w.right > 1000000 || w.bottom > 1000000) continue;
        screens.push_back({s.key, w, s.dpi, s.label});
    }
    if (!area(context.screen)) return Result::Blocked;
    if (base.revision != context.revision || baseline != next || base.screen != context.screen)
        previous.reset();
    base = context;
    baseline = std::move(next);
    pending = baseline;
    ready = true;
    return Result::Accepted;
}

void Editor::invalidate()
{
    ready = false;
    screens.clear();
    cancel();
}

Placement* Editor::editable(uint64_t id)
{
    if (active() && !drag)
        for (auto& p : pending)
            if (p.id == id && p.kind != Surface::TopBar && area(p.screen)) return &p;
    return nullptr;
}

bool Editor::add(uint64_t id, Surface kind, uint64_t screen, uint64_t source)
{
    const auto* a = area(screen);
    if (!active() || drag || !a || !id || find(id) || lookup(baseline, id) ||
        pending.size() >= maxPlacements || (kind != Surface::Clock && kind != Surface::Calendar))
        return false;
    Placement p{id, screen, kind};
    if (source) {
        auto* original = editable(source);
        if (!original || original->kind != kind || !a->contains(*original)) return false;
        p = *original;
        p.id = id;
        p.locked = false;
        p.visible = true;
        p.x = bounded(p.x + 24., width(*a) - p.width);
        p.y = bounded(p.y + 24., height(*a) - p.height);
    } else if (!defaults(p, *a, pending.size())) return false;
    pending.push_back(p);
    return true;
}

bool Editor::remove(uint64_t id)
{
    const auto* p = editable(id);
    if (!p || p->locked) return false;
    std::erase_if(pending, [id](const auto& item) { return item.id == id; });
    return true;
}

bool Editor::lock(uint64_t id)
{
    auto* p = editable(id);
    if (!p) return false;
    p->locked = !p->locked;
    return true;
}

bool Editor::show(uint64_t id)
{
    auto* p = editable(id);
    if (!p) return false;
    p->visible = !p->visible;
    return true;
}

bool Editor::material(uint64_t id, Style style)
{
    auto* p = editable(id);
    if (!p || style > Style::Glass) return false;
    p->style = style; // preference only, never a request to start capture
    return true;
}

bool Editor::reset(uint64_t id)
{
    auto* p = editable(id);
    return p && !p->locked && defaults(*p, *area(p->screen), 0);
}

bool Editor::position(Placement& p, const Area& target, double x, double y,
                      lume::widget::SnapState* snap) const
{
    const double maxX = width(target) - p.width, maxY = height(target) - p.height;
    if (maxX < 0 || maxY < 0) return false;
    auto next = p;
    next.screen = target.key;
    next.x = bounded(x, maxX);
    next.y = bounded(y, maxY);
    if (snap) {
        std::vector<Box> neighbors;
        for (const auto& other : pending)
            if (other.id != p.id && other.visible && other.kind != Surface::TopBar &&
                target.contains(other)) neighbors.push_back(box(target.pixels(other)));
        const auto rect = target.pixels(next);
        const auto resolved = lume::widget::ResolveWidgetMove(box(rect), neighbors, box(target.work),
                              *snap, lume::widget::SnapSpacing(target.dpi));
        if (snap->horizontal.active)
            next.x = bounded((double(resolved.x) - target.work.left) * 96. / target.dpi, maxX);
        if (snap->vertical.active)
            next.y = bounded((double(resolved.y) - target.work.top) * 96. / target.dpi, maxY);
    }
    if (!target.contains(next)) return false;
    p = next;
    return true;
}

bool Editor::transfer(uint64_t id, uint64_t screen)
{
    auto* p = editable(id);
    const auto* to = area(screen);
    if (!p || p->locked || !to || p->screen == screen) return false;
    const auto& from = *area(p->screen);
    if (!from.contains(*p)) return position(*p, *to, 24, 24, nullptr);
    const auto r = from.pixels(*p);
    const auto dip = zen::storeCenter({r.left + (r.right - r.left) / 2, r.top + (r.bottom - r.top) / 2},
                                      from.work, from.dpi);
    const auto center = zen::restoreCenter(dip, to->work, to->dpi);
    return center && position(*p, *to, (center->x - to->work.left) * 96. / to->dpi - p->width / 2.,
                               (center->y - to->work.top) * 96. / to->dpi - p->height / 2., nullptr);
}

bool Editor::nudge(uint64_t id, int dx, int dy, bool snap)
{
    auto* p = editable(id);
    lume::widget::SnapState state{};
    return p && !p->locked && position(*p, *area(p->screen), double(p->x) + dx,
                                      double(p->y) + dy, snap ? &state : nullptr);
}

bool Editor::resize(Placement& p, const Placement& start, int percent, zen::Corner corner) const
{
    const auto& a = *area(start.screen);
    if (!a.contains(start) || percent <= 0) return false;
    const bool left = corner == zen::Corner::TopLeft || corner == zen::Corner::BottomLeft;
    const bool top = corner == zen::Corner::TopLeft || corner == zen::Corner::TopRight;
    const double right = double(start.x) + start.width, bottom = double(start.y) + start.height;
    const double roomX = left ? right : width(a) - start.x;
    const double roomY = top ? bottom : height(a) - start.y;
    const double minFactor = std::min(1., std::max(96. / start.width, 64. / start.height));
    const double factor = std::clamp(percent / 100., minFactor,
                                     std::min(roomX / start.width, roomY / start.height));
    auto next = start;
    next.width = bounded(start.width * factor, roomX);
    next.height = bounded(start.height * factor, roomY);
    if (left) next.x = bounded(right - next.width, width(a) - next.width);
    if (top) next.y = bounded(bottom - next.height, height(a) - next.height);
    if (!a.contains(next)) return false;
    p = next;
    return true;
}

bool Editor::scale(uint64_t id, int percent)
{
    auto* p = editable(id);
    return p && !p->locked && resize(*p, *p, percent, zen::Corner::BottomRight);
}

bool Editor::begin(uint64_t id, POINT cursor, std::optional<zen::Corner> corner)
{
    const auto* p = editable(id);
    if (!p || !p->visible || p->locked || !area(p->screen)->contains(*p)) return false;
    const auto r = area(p->screen)->pixels(*p);
    if (!PtInRect(&r, cursor)) return false;
    drag = Drag{*p, cursor, corner, {}, {}};
    if (corner) drag->resize.emplace(r, *corner, cursor, 100);
    return true;
}

bool Editor::update(POINT cursor, bool snap)
{
    if (!active() || !drag) return false;
    const auto& start = drag->start;
    auto& p = *std::find_if(pending.begin(), pending.end(),
                            [&](const auto& item) { return item.id == start.id; });
    if (cursor.x == drag->cursor.x && cursor.y == drag->cursor.y) {
        p = start;
        drag->snap = {};
        return true;
    }
    if (drag->resize)
        return resize(p, start, drag->resize->move(cursor).percent, *drag->corner);
    const auto& from = *area(start.screen);
    for (const auto& to : screens) {
        if (!PtInRect(&to.work, cursor)) continue;
        if (!snap || p.screen != to.key) drag->snap = {};
        const double x = start.x + (cursor.x - to.work.left) * 96. / to.dpi -
                         (drag->cursor.x - from.work.left) * 96. / from.dpi;
        const double y = start.y + (cursor.y - to.work.top) * 96. / to.dpi -
                         (drag->cursor.y - from.work.top) * 96. / from.dpi;
        return position(p, to, x, y, snap ? &drag->snap : nullptr);
    }
    return false;
}

void Editor::end(bool keep)
{
    if (drag && !keep)
        for (auto& p : pending)
            if (p.id == drag->start.id) p = drag->start;
    drag.reset();
}

void Editor::cancel()
{
    drag.reset();
    pending = baseline;
}

Result Editor::apply() { return submit(Action::Apply); }
Result Editor::undo() { return submit(Action::Undo); }

Result Editor::submit(Action action)
{
    const bool undoing = action == Action::Undo;
    if (!active() || drag || (undoing ? !canUndo() : !dirty())) return Result::Blocked;
    const auto reject = [&](Result r) {
        if (r == Result::Conflict || r == Result::Stale) invalidate();
        else cancel();
        return r;
    };
    if (!commit || base.revision == UINT64_MAX || sequence == UINT64_MAX)
        return reject(Result::Blocked);
    const auto& next = undoing ? *previous : pending;
    if (!validLayout(next)) return reject(Result::Invalid);
    // Retain inaccessible originals unchanged. Neither removal nor undo
    // may silently take ownership of an absent or quarantined display.
    for (const auto& p : baseline) {
        const auto* after = lookup(next, p.id);
        if ((!after || *after != p) && !area(p.screen)) return reject(Result::Blocked);
    }
    for (const auto& p : next) {
        const auto* old = lookup(baseline, p.id);
        const auto* a = area(p.screen);
        if ((!old || *old != p) && (!a || !a->contains(p))) return reject(Result::Blocked);
    }
    // Keep borrowed values stable even if the host invalidates us during a write.
    Layout candidate = next;
    const Command request{action, base, ++sequence};
    writing = true;
    Receipt reply{};
    try { reply = commit(request, baseline, candidate); }
    catch (...) { writing = false; return reject(Result::Failed); }
    writing = false;
    if (!ready || !matchesReply(request, reply.command, base)) return reject(Result::Stale);
    if (reply.result != Result::Accepted) return reject(reply.result);
    if (reply.revision != base.revision + 1) return reject(Result::Stale);
    if (undoing) previous.reset();
    else previous = std::move(baseline);
    baseline = std::move(candidate);
    base.revision = reply.revision;
    pending = baseline;
    return Result::Accepted;
}

} // namespace vitra::e15::r
