#pragma once

#include "../e15/contracts.h"

// Process-local decisions only. These values grant no permissions, hold no
// handles and must not be written to disk, shared memory or the existing ABI.
namespace vitra::i9 {
using Id = std::uint64_t;

// C01-C06. One owner per session/screen. A source can outlive a binding.
// Coverage is the padded, outward-rounded physical footprint, half-open.
struct HostKey {
    Id session{}, screen{}, topology{}, generation{};
    bool operator==(const HostKey&) const = default;
};
struct Binding {
    HostKey host;
    Id device{}, capture{}, surface{}, version{}, grant{};
    bool operator==(const Binding&) const = default;
};
struct Bounds {
    std::int32_t left{}, top{}, right{}, bottom{};
    constexpr bool covers(Bounds b) const {
        return b.left < b.right && b.top < b.bottom && left <= b.left && top <= b.top &&
               right >= b.right && bottom >= b.bottom;
    }
};
struct RenderInput {
    Binding binding;
    Id geometry{}, material{}, foreground{};
    bool operator==(const RenderInput&) const = default;
};
struct Submission {
    RenderInput input;
    Id frame{}, content{};
    Bounds coverage;
    bool submitted{};
};

// Called again on delivery with the UI's *current* authorization, visibility
// and exclusion decision. Solid has no binding. Newer source frames queued
// after submission do not invalidate a completed, non-regressing frame.
constexpr bool mayShow(const Submission& frame, const RenderInput& current, Bounds need,
                       Id lastFrame, Id lastContent, bool authorized, bool excluded)
{
    const auto& b = current.binding;
    return authorized && excluded && b.host.session && b.host.screen && b.host.topology &&
           b.host.generation && b.device && b.capture && b.surface && b.version && b.grant &&
           current == frame.input && frame.submitted && frame.frame > lastFrame &&
           frame.content && frame.content >= lastContent && frame.coverage.covers(need);
}

// C09. Keep the original deadline on repeated stops. The owner is the
// process instance (never just a PID); a timeout is not a completion.
inline constexpr Id confirmationLimitMs = 2000;
constexpr bool freshHeartbeat(Id now, Id advancedAt)
{
    return now >= advancedAt && now - advancedAt < confirmationLimitMs;
}
enum class CaptureState { Stopped, Active, Stopping, Unconfirmed };
struct StopRequest {
    Id group{}, round{}, owner{}, screen{};
    bool operator==(const StopRequest&) const = default;
};
struct StopReceipt {
    StopRequest request;
    bool hidden{}, released{}, workerExited{};
};
constexpr CaptureState stopState(StopRequest pending, StopReceipt receipt, Id began, Id now)
{
    if (pending.group && pending.round && pending.owner && pending.screen &&
        receipt.request == pending && receipt.hidden && receipt.released && receipt.workerExited)
        return CaptureState::Stopped;
    return freshHeartbeat(now, began) ? CaptureState::Stopping : CaptureState::Unconfirmed;
}

// C10. Partition by build/run, scenario and round outside each stream.
// A missing or invalid sample cannot be counted as zero work.
enum class Missing { None, Unavailable, Disjoint, Incomplete };
struct Measurement {
    Id screen{}, surface{}, source{}, device{};
    e15::FrameSample sample;
    Id mipBuilds{}, iconCpuUs{}, usefulDraws{}, redundantDraws{};
    Missing missing{Missing::None};
    constexpr bool usable() const {
        return screen && surface && source && device && missing == Missing::None &&
               sample.frame && e15::validSample(sample);
    }
};

// C11/C13. Optimistic checks precede all writes. A stale or cancelled plan
// cannot apply a subset. Saving a preview cannot imply consent to takeover.
struct Revision {
    Id profile{}, screen{}, revision{};
    bool operator==(const Revision&) const = default;
};
struct ImportPlan {
    Revision expected;
    Id request{}, sourceSnapshot{};
    constexpr bool mayCommit(Revision current, Id source, bool confirmed, bool targetsValid) const {
        return request && current.profile && current.screen && expected == current && source &&
               sourceSnapshot == source && confirmed && targetsValid;
    }
};
struct ShellIntent {
    Revision expected;
    Id request{};
    e15::ShellMode mode{};
    bool confirmed{};
    constexpr bool allowed(Revision current, bool ready) const {
        using Mode = e15::ShellMode;
        return request && (mode == Mode::Coexist ||
            ((mode == Mode::Fusion || mode == Mode::Immersive) && confirmed && ready &&
             current.profile && current.screen && expected == current));
    }
};
struct AppBarLease {
    Id screen{}, explorer{}, generation{};
    unsigned edge{};
    bool operator==(const AppBarLease&) const = default;
};
struct WorkAreaSnapshot {
    AppBarLease lease;
    Id geometry{};
    unsigned dpi{};
    Bounds work, reserved;
    constexpr bool current(AppBarLease active, Id version) const {
        return active.screen && active.explorer && active.generation && active.edge < 4 &&
               lease == active && geometry && geometry == version && dpi &&
               work.covers(work) && reserved.covers(reserved);
    }
};

// C12. Each satellite must have an independently verified current edge.
// Guard, journal and system-owner checks are performed by ShellManager.
constexpr bool entriesReady(bool local, bool tray, bool saved, std::size_t expected,
                            std::size_t ready, bool allIdentified)
{
    return local && tray && saved && expected && ready == expected && allIdentified;
}

constexpr bool canSave(Revision expected, Revision current, bool writable,
                       std::span<const e15::Placement> layout, std::uint32_t version)
{
    return writable && current.profile && current.screen && expected == current &&
           current.revision != (std::numeric_limits<Id>::max)() && e15::validLayout(layout, version);
}
} // namespace vitra::i9
