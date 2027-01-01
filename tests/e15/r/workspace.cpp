// Synthetic work areas only. No Shell lookup, broadcast, hooks or system writes.
#include "fixture.h"
#include "e15/i/shell_visibility.h"

namespace {
using namespace vitra;
using namespace vitra::e15;
using namespace vitra::e15::r;
using namespace vitra::e15::r::test;

void replay(UINT dpi, int edge)
{
    auto original = displays();
    auto expanded = original;
    for (size_t i = 0; i < original.size(); ++i) {
        auto& s = original[i];
        s.dpi = i ? dpi : 96;
        expanded[i].dpi = s.dpi;
        // A confirmed top reservation remains during both modes.
        auto& work = expanded[i].work = s.monitor;
        const auto inset = MulDiv(32, int(s.dpi), 96);
        work.top += inset;
        s.work = work;
        switch (edge) {
        case 0: s.work.left += inset; break;
        case 1: s.work.top += inset; break;
        case 2: s.work.right -= inset; break;
        case 3: s.work.bottom -= inset; break;
        }
    }
    Writer writer;
    writer.saved = {{1,11,Surface::Clock,48,36,312,192},
                    {2,22,Surface::Calendar,32,48,320,280}};
    Editor editor(std::ref(writer));
    auto ctx = initial;
    const auto publish = [&](const std::vector<dock::Screen>& confirmed) {
        ++ctx.topology;
        const auto scan = dock::identifyDisplays(ctx.topology, confirmed, original);
        check(editor.load(ctx, scan, writer.saved) == Result::Accepted, "confirmed topology");
        for (const auto& s : confirmed) {
            const auto& a = *editor.area(s.key);
            const auto& p = *editor.find(s.primary ? 1 : 2);
            const auto bounds = a.pixels(p);
            check(EqualRect(&a.work, &s.work) && a.contains(p) &&
                  bounds.left == s.work.left + MulDiv(int(p.x), int(s.dpi), 96) &&
                  bounds.top == s.work.top + MulDiv(int(p.y), int(s.dpi), 96),
                  "double reservation or stale pixel anchor");
        }
    };
    publish(original);
    const auto initialRect = editor.area(22)->pixels(*editor.find(2));
    ShellVisibility gate(61);
    check(gate.arm(61) && gate.shouldHide(61), "ready generation");
    // First display returns a new rectangle. The second times out. No
    // half-updated topology is published to the editor or used for a drag.
    auto observed = original;
    observed[0].work = expanded[0].work;
    check(editor.nudge(1,10,10) && editor.dirty(), "preview");
    gate.stop();
    editor.invalidate();
    check(!gate.shouldHide(61) && !gate.arm(61) && !editor.active() && !editor.dirty(),
          "partial takeover kept old intent");
    observed[0].work = original[0].work;
    publish(observed);
    const auto oldContext = ctx;
    const Command delayed{Action::SelectImmersive, oldContext, 1};
    ShellVisibility next(62);
    check(next.arm(62) && !next.shouldHide(61), "late hide");
    publish(expanded);
    check(checkCommand(delayed, ctx, 1, editor.saved(), true) == Result::Stale,
          "late screen acknowledgement");
    const auto rect = editor.area(22)->pixels(*editor.find(2));
    check(editor.begin(2, {rect.left+50,rect.top+50}, {}) &&
          editor.update({rect.left+100,rect.top+80}), "drag during temporary reveal");
    {
        const auto reveal = next.reveal(62);
        check(reveal && !next.shouldHide(62), "temporary entry");
        // Explorer restart or guard loss first stops listeners, then returns
        // only actually changed screens in reverse order.
        next.stop();
        editor.invalidate();
        check(checkCommand({Action::RestoreWindows, oldContext, 2}, ctx, 0, {}, false)
              == Result::Accepted, "recovery behind stale editor command");
        observed = expanded;
        for (size_t i : {1u, 0u}) {
            check(EqualRect(&observed[i].work, &expanded[i].work), "changed ownership");
            observed[i].work = original[i].work;
            check(!editor.active() && !editor.dragging() && !editor.update({120,80}),
                  "used unconfirmed return");
        }
        ++ctx.epoch;
        publish(observed);
    }
    const auto finalRect = editor.area(22)->pixels(*editor.find(2));
    check(!next.outstanding() && !next.shouldHide(62) && !next.arm(63) &&
          EqualRect(&initialRect, &finalRect) && !writer.calls && !editor.dirty(),
          "old release re-hid or modified layout");
    std::printf("D01 work replay dpi=%u edge=%d B=(%ld,%ld)->(%ld,%ld)->(%ld,%ld) writes=0\n",
                dpi, edge, initialRect.left, initialRect.top, rect.left, rect.top, finalRect.left, finalRect.top);
}
} // namespace

int main()
{
    for (auto dpi : {96u,120u,144u,192u})
        for (int edge = 0; edge < 4; ++edge) replay(dpi, edge);
}
