#include "fixture.h"

namespace {
using namespace vitra;
using namespace vitra::e15;
using namespace vitra::e15::r;
using namespace vitra::e15::r::test;

void run()
{
    const auto history = displays();
    const Placement original{2,22,Surface::Calendar,800,400,320,280,false,true,Style::Glass};
    Writer writer;
    writer.saved = {{1,11,Surface::Clock,100,100,312,192}, original};
    Editor editor(std::ref(writer));
    auto ctx = initial;
    const auto load = [&](std::vector<dock::Screen> current) {
        ++ctx.topology;
        ++ctx.epoch;
        ctx.revision = writer.revision;
        const auto scan = dock::identifyDisplays(ctx.topology, std::move(current), history);
        return editor.load(ctx, scan, writer.saved);
    };
    check(load(history) == Result::Accepted, "dual screen");
    const auto old = ctx;
    for (int step = 0; step < 10 * 6; ++step) {
        const auto fault = (step + step / 6) % 6; // Vary the preceding topology each round.
        auto changed = history;
        auto& b = changed[1];
        switch (fault) {
        case 0: b.incomplete = true; break;
        case 1: b.paths.push_back({{3,1},3,33,500}); break; // clone
        case 2: b.paths.front().model++; break; // same port, new panel
        case 3: b.key = b.paths.front().interfaceKey = 33; break; // ambiguous same-model history
        case 4: { const auto copy = b; changed.push_back(copy); break; }
        case 5: b.dpi = 0; break;
        }
        check(load(changed) == Result::Accepted && !editor.area(22) && !editor.area(33) &&
              !editor.transfer(1,22) && !editor.transfer(2,11) && !editor.remove(2) &&
              !editor.material(2,Style::Solid) && !editor.show(2) &&
              *editor.find(2) == original, "quarantined or unresolved profile modified");
    }
    auto missing = history;
    missing.erase(missing.begin());
    missing.front().primary = true;
    check(load(missing) == Result::Blocked && !editor.active(), "offline home adopted primary");
    check(editor.load(old, dock::identifyDisplays(ctx.topology, history), writer.saved) == Result::Stale,
          "old context accepted");
    for (int cycle = 0; cycle < 10; ++cycle) {
        check(load(history) == Result::Accepted && editor.begin(1,{200,200},{}) &&
              editor.update({-1550,40}) && editor.find(1)->screen == 22, "cross-screen drag");
        check(editor.load(old, dock::identifyDisplays(old.topology, history), writer.saved) == Result::Stale &&
              editor.dragging() && editor.find(1)->screen == 22, "late scan canceled newer gesture");
        check(load({history.front()}) == Result::Accepted && !editor.dragging() &&
              !editor.update({400,400}) && !editor.dirty() && editor.apply() == Result::Blocked,
              "disconnect during drag");
        check(editor.nudge(1, 1, 0, false) && editor.apply() == Result::Accepted &&
              writer.saved.at(1) == original, "offline profile rewritten");
        auto next = history;
        next.front().primary = false;
        next.back().primary = true;
        next.back().handle = HMONITOR(3);
        next.back().dpi = 144;
        next.back().work = {-1440,-200,0,700};
        check(load(next) == Result::Accepted && editor.area(22) &&
              !editor.area(22)->contains(original) && *editor.find(2) == original,
              "resolution change must not resave a clamped profile");
        check(editor.reset(2) && editor.area(22)->contains(*editor.find(2)) &&
              editor.find(2)->style == Style::Theme, "recover off-screen item");
        editor.cancel();
        check(load(history) == Result::Accepted && editor.area(22)->contains(original) &&
              *editor.find(2) == original, "reconnect lost confirmed geometry");
    }
    check(writer.calls == 10 && writer.valid, "unexpected topology writes");
    std::puts("R2 Displays: 6 isolation inputs x10, 10 disconnect/primary swap/DPI/return cycles, 10 explicit writes");
}
} // namespace

int main() { run(); }
