#include "i9/contracts.h"
#include "recovery.h"
#include <array>
#include <cstdio>
#include <stdexcept>

namespace {
using namespace vitra;
using namespace i9;

void check(bool condition, const char* reason)
{
    if (!condition) throw std::runtime_error(reason);
}

void submissions()
{
    constexpr HostKey host{11, 22, 1, 2};
    constexpr RenderInput current{{host, 3, 4, 9, 82, 7}, 5, 6, 7};
    constexpr Bounds view{-1920, -40, -1600, 100};
    constexpr Submission good{current, 102, 9, {-1920, -42, -1580, 100}, true};
    const auto accept = [&](Submission frame) { return mayShow(frame, current, view, 101, 9, true, true); };
    check(accept(good), "C01-C06: complete authorized frame");
    auto other = good;
    ++other.input.binding.host.session;
    check(!accept(other), "C01: independent session shared a host");
    other = good;
    ++other.input.binding.host.screen;
    check(!accept(other), "C01: wrong monitor");
    other = good;
    ++other.coverage.left;
    check(!accept(other) && !view.covers({0, 0, 0, 0}), "C02: incomplete or empty footprint");
    check(!mayShow(good, current, view, 101, 9, false, true) &&
          !mayShow(good, current, view, 101, 9, true, false), "C03: solid or unexcluded");
    for (auto field : {&Binding::device, &Binding::capture, &Binding::surface, &Binding::version, &Binding::grant}) {
        other = good;
        --(other.input.binding.*field);
        check(!accept(other), "C04/C05: revoked or previous binding");
    }
    other = good;
    ++other.input.geometry;
    check(!accept(other), "C06: moved surface");
    other = good;
    other.submitted = false;
    check(!accept(other) && !mayShow(good, current, view, 102, 9, true, true) &&
          !mayShow(good, current, view, 101, 10, true, true), "C06: busy, duplicate or stale");
}

void protection()
{
    constexpr StopRequest stop{1, 5, 99, 100};
    StopReceipt result{stop, true, true, true};
    check(stopState(stop, result, 300, 400) == CaptureState::Stopped, "C09: joined worker");
    for (auto field : {&StopReceipt::hidden, &StopReceipt::released, &StopReceipt::workerExited}) {
        auto partial = result;
        partial.*field = false;
        check(stopState(stop, partial, 300, 2299) == CaptureState::Stopping &&
              stopState(stop, partial, 300, 2300) == CaptureState::Unconfirmed, "C09: premature stop");
    }
    for (auto field : {&StopRequest::group, &StopRequest::round, &StopRequest::owner, &StopRequest::screen}) {
        auto stale = stop;
        --(stale.*field);
        check(stopState(stale, result, 300, 2600) == CaptureState::Unconfirmed, "C09: stale receipt");
    }
    check(stopState(stop, result, 300, 2600) == CaptureState::Stopped, "C09: late valid proof");
    check(freshHeartbeat(2099, 100) && !freshHeartbeat(2100, 100) && !freshHeartbeat(2101, 100) &&
          !freshHeartbeat(50, 100), "C12: heartbeat boundary");
    check(entriesReady(true, true, true, 2, 2, true) && !entriesReady(true, false, true, 2, 2, true) &&
          !entriesReady(true, true, true, 2, 1, true) && !entriesReady(true, true, true, 2, 2, false),
          "C12: readiness without tray, all screens or identity");
    checkRecovery();
}

void product()
{
    Measurement sample{1, 2, 3, 1, {1, 50, e15::Layer::Glass, e15::Reason::Damage, 200, true}};
    check(sample.usable(), "C10: complete sample");
    sample.missing = Missing::Disjoint;
    check(!sample.usable(), "C10: missing data treated as zero work");
    constexpr Revision current{1, 2, 15}, stale{1, 2, 14};
    const ImportPlan plan{current, 3, 4};
    check(plan.mayCommit(current, 4, true, true) && !plan.mayCommit(stale, 4, true, true) &&
          !plan.mayCommit(current, 3, true, true) && !plan.mayCommit(current, 4, false, true) &&
          !plan.mayCommit(current, 4, true, false), "C11: stale, cancelled or partial import");
    ShellIntent intent{current, 5, e15::ShellMode::Immersive};
    check(!intent.allowed(current, true), "C11: preview took over");
    intent.confirmed = true;
    check(intent.allowed(current, true) && !intent.allowed(stale, true) &&
          !intent.allowed(current, false), "C11: stale takeover");
    intent.mode = e15::ShellMode::Coexist;
    check(intent.allowed(stale, false), "C11: blocked restoration");
    constexpr AppBarLease lease{2, 7, 5, 1};
    constexpr WorkAreaSnapshot area{lease, 2, 120, {0, 50, 200, 500}, {0, 0, 200, 50}};
    check(area.current(lease, 2) && !area.current(lease, 1) &&
          !area.current({2, 8, 5, 1}, 2) && !area.current({2, 7, 4, 1}, 2), "C11: stale AppBar");
    constexpr std::array items{e15::Placement{1, 2, e15::Surface::TopBar, 0, 0, 160, 40}};
    check(canSave(current, current, true, items, 1) && !canSave(stale, current, true, items, 1) &&
          !canSave(current, current, false, items, 1) && !canSave(current, current, true, items, 2),
          "C13: conflict, read-only or incompatible layout");
}
} // namespace

int main()
{
    try {
        submissions();
        protection();
        product();
        std::puts("I9.0: C01-C06, C09-C13 core positive and negative cases passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
