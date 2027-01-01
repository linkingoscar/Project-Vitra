#include "fixture.h"
#include <array>

namespace {
using namespace vitra;
using namespace vitra::e15;
using namespace vitra::e15::r;
using namespace vitra::e15::r::test;

void geometry()
{
    Writer writer;
    writer.saved = {{1,11,Surface::Clock,100,100,200,100},
                    {2,11,Surface::Calendar,500,100,200,200},
                    {3,11,Surface::Clock,300,400,200,100,false,false},
                    {4,22,Surface::Clock,300,400,200,100},
                    {5,11,Surface::TopBar,0,0,1920,32}};
    Editor e(std::ref(writer));
    check(e.load(initial, topology(), writer.saved) == Result::Accepted, "load");
    check(!e.remove(5) && !e.nudge(5, 1, 2) && !e.lock(5), "top bar not editable");
    check(e.begin(1, {200,182}, {}) && e.update({389,182}) && e.find(1)->x == 292,
          "visible neighbor, eight DIP gap");
    check(e.update({402,182}) && e.find(1)->x == 292, "hysteresis");
    check(e.update({402,182}, false) && e.find(1)->x == 302, "snap override");
    check(e.update({395,582}) && e.find(1)->x == 295, "hidden or other screen neighbor");
    check(e.update({104,182}) && e.find(1)->x == 0, "work edge");
    check(e.update({-1789,28}) && e.find(1)->screen == 22 && e.find(1)->x == 0,
          "negative origin mixed DPI");
    check(e.update({-1783,28}) && e.find(1)->x == 0, "target hysteresis");
    check(e.update({110,182}) && e.find(1)->x == 10, "old snap not retained");
    e.end(false);
    check(!e.dirty() && !e.dragging(), "capture loss");

    using C = zen::Corner;
    for (const auto corner : {C::TopLeft, C::TopRight, C::BottomLeft, C::BottomRight}) {
        const bool left = corner == C::TopLeft || corner == C::BottomLeft;
        const bool top = corner == C::TopLeft || corner == C::TopRight;
        const POINT grab{left ? 100L : 299L, top ? 132L : 231L};
        check(e.begin(1, grab, corner) &&
              e.update({grab.x + (left ? -40 : 40), grab.y + (top ? -20 : 20)}), "corner");
        const auto& p = *e.find(1);
        check(p.width > 200 && p.height > 100 && (left ? p.x + p.width == 300 : p.x == 100)
              && (top ? p.y + p.height == 200 : p.y == 100), "opposite anchor");
        e.end(false);
    }
    check(e.transfer(1,22) && e.nudge(1, 3000, 3000, false), "transfer");
    const auto& area = *e.area(22);
    const auto r = area.pixels(*e.find(1));
    check(area.contains(*e.find(1)) && r.right == -1 && r.bottom == 840, "fractional edge");
    check(e.lock(1) && !e.begin(1, {r.right-1,r.bottom-1}, {}) && !e.scale(1, 150) &&
          !e.transfer(1, 11) && !e.reset(1) && !e.remove(1) && e.lock(1), "locked geometry");
    check(e.reset(1) && e.find(1)->width == 312 && e.find(1)->screen == 22, "scoped reset");
    e.cancel();
    check(!e.dirty() && !writer.calls, "preview wrote");
}

void transactions()
{
    Writer writer;
    Editor e(std::ref(writer));
    check(e.load(initial, topology(), {}) == Result::Accepted &&
          e.add(1, Surface::Clock,11) && e.add(2, Surface::Clock,11,1) &&
          e.add(3, Surface::Calendar,11) && !e.add(1, Surface::Calendar,11) &&
          e.show(2) && e.transfer(3,22) && e.material(3,Style::Solid) && e.lock(3),
          "independent instances");
    check(e.apply() == Result::Accepted && e.apply() == Result::Blocked && writer.calls == 1 &&
          writer.saved.size() == 3 && writer.saved[1].visible == false &&
          writer.saved[2].id == 3 && writer.saved[2].screen == 22 &&
          writer.saved[2].style == Style::Solid && writer.saved[2].locked, "atomic apply");
    const auto confirmed = writer.saved;
    writer.result = Result::Blocked;
    check(e.transfer(1,22) && e.apply() == Result::Blocked && *e.find(1) == confirmed.front() &&
          writer.saved == confirmed && e.canUndo(), "unready destination lost the original");
    Editor restart(std::ref(writer));
    check(restart.load(e.context(), topology(), confirmed) == Result::Accepted &&
          !restart.canUndo() && *restart.find(3) == confirmed[2], "restart");
    writer.result = Result::Failed;
    check(e.remove(1) && e.apply() == Result::Failed && e.canUndo() && !e.dirty() &&
          writer.saved == confirmed && e.context().revision == 1, "write failure");
    check(e.undo() == Result::Failed && e.canUndo(), "failed undo consumed history");
    writer.result = Result::Accepted;
    check(e.remove(1) && e.apply() == Result::Accepted && !e.find(1) && e.find(2) &&
          e.undo() == Result::Accepted && writer.saved == confirmed && writer.revision == 3 &&
          e.undo() == Result::Blocked, "single-step independent undo");
    writer.result = Result::Conflict;
    check(e.transfer(1,22) && e.apply() == Result::Conflict && !e.active() &&
          !e.remove(1) && !e.dirty() && writer.saved == confirmed && writer.valid, "reload required");
    auto duplicate = confirmed;
    duplicate[1].id = duplicate[0].id;
    check(e.load(initial, topology(), duplicate) == Result::Invalid &&
          e.load(initial, topology(), confirmed, contractVersion + 1) == Result::Invalid &&
          !e.active(), "unknown or corrupt layout");
    check(e.load(initial, topology(), {}) == Result::Accepted, "empty");
    for (uint64_t i = 1; i <= maxPlacements; ++i) check(e.add(i, Surface::Clock, 11), "fill");
    check(!e.add(99, Surface::Calendar, 11), "capacity");
}

void replies()
{
    for (int fault = 0; fault < 3; ++fault) {
        std::optional<Editor> session;
        auto& e = session.emplace([&](Command c, Items, Items) {
            if (!fault) ++c.request;
            if (fault == 1) session->invalidate();
            return Receipt{c, Result::Accepted, fault == 2 ? 2ull : 1ull};
        });
        check(e.load(initial, topology(), {}) == Result::Accepted &&
              e.add(7,Surface::Clock,11) && e.apply() == Result::Stale &&
              !e.active() && e.saved().empty() && !e.canUndo(), "late or mismatched receipt");
    }
}
} // namespace

int main()
{
    geometry();
    transactions();
    replies();
    std::puts("R1 layout: 4 corners, snap/override, negative 125%, lock, atomic commit, rollback, undo and restart");
}
