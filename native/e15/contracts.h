#pragma once

// Borrowed spans are valid only for the call. These are process-local values,
// never a wire format, a file layout or proof of capture authorization.
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

namespace vitra::e15 {

struct Context {
    std::uint64_t screen{}, topology{}, revision{}, epoch{};
    bool operator==(const Context&) const = default;
};

enum class Surface : std::uint8_t { TopBar = 1, Clock, Calendar };
enum class Style : std::uint8_t { Theme, Solid, Glass };

struct Placement {
    std::uint64_t id{}, screen{};
    Surface kind{};
    float x{}, y{}, width{}, height{}; // DIPs relative to this screen's work area
    bool locked{}, visible{true};
    Style style{Style::Theme};
    bool operator==(const Placement&) const = default;
};

inline constexpr std::size_t maxPlacements = 64;
inline constexpr std::uint32_t contractVersion = 1;

// Check in DIPs before rounding. The host also checks the selected screen's
// identity and final pixel rectangle at the current DPI before committing.
constexpr bool fits(const Placement& item, double workWidth, double workHeight)
{
    constexpr double limit = (std::numeric_limits<std::int32_t>::max)();
    return workWidth <= limit && workHeight <= limit &&
           item.x >= 0 && item.y >= 0 && item.width > 0 && item.height > 0 &&
           double(item.x) + item.width <= workWidth && double(item.y) + item.height <= workHeight;
}

// Validate the entire draft, including hidden and currently offline items.
// One bounded scan for duplicates keeps the check allocation-free.
constexpr bool validLayout(std::span<const Placement> items, std::uint32_t version = contractVersion)
{
    if (version != contractVersion || items.size() > maxPlacements) return false;
    constexpr double limit = (std::numeric_limits<std::int32_t>::max)();
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& item = items[i];
        if (!item.id || !item.screen || item.kind < Surface::TopBar || item.kind > Surface::Calendar ||
            item.style > Style::Glass || !fits(item, limit, limit)) return false;
        for (std::size_t j = 0; j < i; ++j)
            if (items[j].id == item.id) return false;
    }
    return true;
}

enum class Action : std::uint8_t {
    OpenControlCenter = 1, OpenComponentCenter, OpenEditor, OpenSettings, OpenCalendar,
    AddTopBar, AddClock, AddCalendar, Update, Remove,
    Apply, Cancel, Undo, Reset, StopCapture, EnterPresentation, Exit,
    SelectFusion, SelectImmersive, RevealTaskbar, RestoreWindows
};

// Read-only projection for the control center. Map explicitly from Rust.
// Only the coordinator may change Shell state, including during fallback.
enum class ShellMode : std::uint8_t { Unknown, Coexist, Fusion, Immersive };
enum class ShellIssue : std::uint8_t {
    None, Starting, MissingGuard, UnknownOwner, MissingTray, UnreadyScreen,
    BackupFailed, Unconfirmed, UserOverride, RecoveryPending
};
struct ShellStatus {
    ShellMode preference{ShellMode::Unknown}, effective{ShellMode::Coexist};
    ShellIssue issue{ShellIssue::Starting};
    bool guarded{};
    std::uint32_t reveals{};
};

struct Command {
    Action action{};
    Context context{};
    std::uint64_t request{}, target{};
    bool operator==(const Command&) const = default;
};

enum class Result : std::uint8_t { Accepted = 1, Stale, Blocked, Invalid, Conflict, Failed };

// One-way safety intents are routed directly, using the host's own stop
// rounds. There is deliberately no queued toggle, resume or consent action.
constexpr bool protective(Action action)
{
    return action == Action::StopCapture || action == Action::EnterPresentation ||
           action == Action::Exit || action == Action::RestoreWindows;
}

constexpr bool validCommand(const Command& cmd)
{
    const bool instance = cmd.action == Action::Update || cmd.action == Action::Remove;
    return cmd.request && cmd.action >= Action::OpenControlCenter && cmd.action <= Action::RestoreWindows &&
           (cmd.target != 0) == instance;
}

// Validate on the UI thread immediately before dispatch. activeRequest is
// the outstanding ordinary request (0 after consumption or cancellation).
// Only Update and Remove name an existing instance on the issuing screen.
constexpr Result checkCommand(const Command& cmd, Context current, std::uint64_t activeRequest,
                              std::span<const Placement> committed, bool allowed)
{
    if (!validCommand(cmd)) return Result::Invalid;
    if (protective(cmd.action)) return Result::Accepted;
    if (!allowed) return Result::Blocked;
    if (cmd.request != activeRequest || cmd.context.screen != current.screen ||
        cmd.context.topology != current.topology || cmd.context.epoch != current.epoch) return Result::Stale;
    if (cmd.context.revision != current.revision) return Result::Conflict;
    // An isolated profile may still expose recovery UI. No layout edits
    // can originate from an unresolved screen.
    switch (cmd.action) {
    case Action::OpenControlCenter:
    case Action::OpenComponentCenter:
    case Action::OpenSettings:
    case Action::OpenCalendar:
    case Action::Cancel:
        return Result::Accepted;
    default: break;
    }
    if (!current.screen) return Result::Blocked;
    if (!validLayout(committed)) return Result::Invalid;
    if (cmd.target) {
        for (const auto& item : committed)
            if (item.id == cmd.target)
                return item.screen == current.screen ? Result::Accepted : Result::Stale;
        return Result::Stale;
    }
    if (committed.size() == maxPlacements && (cmd.action == Action::AddTopBar ||
        cmd.action == Action::AddClock || cmd.action == Action::AddCalendar)) return Result::Blocked;
    return Result::Accepted;
}

// The owner clears pending before applying a matching result or publishing
// a new revision. A reply echoes the original baseline, even on failure.
constexpr bool matchesReply(const Command& pending, const Command& reply, Context current)
{
    return validCommand(pending) && !protective(pending.action) && pending == reply &&
           pending.context == current;
}

enum class Layer : std::uint8_t { Glass = 1, Icons, TopBar, Clock, Calendar, Panel };
enum class Reason : std::uint32_t {
    Idle = 0, Initial = 1, Damage = 2, Geometry = 4, Material = 8, Retry = 16,
    Animation = 32, Data = 64, Refresh = 128
};

constexpr Reason operator|(Reason a, Reason b)
{
    return Reason(std::uint32_t(a) | std::uint32_t(b));
}

struct FrameSample {
    std::uint64_t frame{}, timeUs{};
    Layer layer{};
    Reason reasons{};
    std::uint64_t copiedBytes{};
    bool submitted{}; // A successful submission is not a display event.
};

constexpr bool validSample(const FrameSample& sample)
{
    constexpr auto known = Reason::Initial | Reason::Damage | Reason::Geometry | Reason::Material |
                           Reason::Retry | Reason::Animation | Reason::Data | Reason::Refresh;
    return sample.layer >= Layer::Glass && sample.layer <= Layer::Panel &&
           !(std::uint32_t(sample.reasons) & ~std::uint32_t(known));
}

// The caller partitions by scenario, round, source and epoch first. Gaps
// remain observable. Never splice interleaved icon and glass samples.
constexpr bool follows(const FrameSample& previous, const FrameSample& next)
{
    return validSample(previous) && validSample(next) && previous.layer == next.layer &&
           previous.frame < next.frame && previous.timeUs < next.timeUs;
}

} // namespace vitra::e15
