#include "atrium/tray_target.h"
#include "tray_organizer.h"

#include <cstdio>
#include <stdexcept>

namespace {
using namespace atrium::tray;
using vitra::dock::TrayButton;

void require(bool value, const char* why)
{
    if (!value) throw std::runtime_error(why);
}

TargetKey model(const TrayButton& b)
{
    return {{b.key.pid, b.key.started, reinterpret_cast<UINT_PTR>(b.key.area)},
            b.key.runtime, {}, {}, b.label};
}

void compare()
{
    const TrayButton a{{reinterpret_cast<HWND>(UINT_PTR(5)), 95, 1ull << 40, {1, 8}}, L"Same", 42};
    auto b = a;
    b.key.runtime.back()++;
    const auto x = model(a), y = model(b);
    const auto result = ResolveTarget(x, x.shell, {y, x});
    require(result.reason == Resolution::Runtime && result.index == 1 &&
            a.matchesInvocation(a) && !b.matchesInvocation(a), "same-name reorder changed click");
    require(StableOrder({x, y}, {y, x}) == std::vector<size_t>{1, 0}, "unstable runtime order");
    require(ResolveTarget(x, x.shell, {y}).reason == Resolution::Missing, "lost target aliased");
    const std::vector<TrayButton> seen{a, b};
    require(ResolveTarget(x, x.shell, {x, x}).reason == Resolution::Ambiguous && !a.uniqueIn(seen),
            "duplicate runtime accepted");
    require(ResolveTarget(x, x.shell, {x, y, y}).reason == Resolution::Runtime &&
            !b.uniqueIn(seen) && b.uniqueIn(std::span(seen).first(1)), "ambiguous batch accepted");

    auto changed = a;
    ++changed.key.started;
    require(ResolveTarget(x, model(changed).shell, {model(changed)}).reason == Resolution::ShellChanged &&
            !changed.matchesInvocation(a), "Explorer PID reuse accepted");
    changed = a;
    changed.label += L"!";
    require(ResolveTarget(x, x.shell, {model(changed)}).reason == Resolution::Conflict &&
            !changed.matchesInvocation(a), "same runtime changed tooltip");
    changed = a;
    ++changed.preference;
    require(ResolveTarget(x, x.shell, {model(changed)}).reason == Resolution::Runtime &&
            !changed.matchesInvocation(a), "preference mismatch ignored");

    changed = a;
    changed.key.runtime.clear();
    auto weaker = model(changed);
    weaker.identity = L"record";
    require(ResolveTarget(weaker, x.shell, {weaker}).reason == Resolution::Record &&
            !changed.matchesInvocation(changed), "record-only invocation");
    weaker.identity.clear();
    weaker.exe = L"example.exe";
    require(ResolveTarget(weaker, x.shell, {weaker}).reason == Resolution::Program &&
            !changed.matchesInvocation(changed), "program-only invocation");
}
}

int main()
{
    try {
        compare();
        std::puts("E13 tray: reorder, ambiguity, Explorer restart and strict invocation passed");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "E13 tray: %s\n", e.what());
        return 1;
    }
}
