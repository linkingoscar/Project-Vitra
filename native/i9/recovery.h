#pragma once

#include <cstdint>

namespace vitra::i9 {

enum class RecoveryJournal : std::uint8_t { Unknown, Missing, Pending, Retired, Failed };
enum class RecoveryReadback : std::uint8_t { Unknown, Unchanged, Restored, Relinquished };
enum class PreferenceWrite : std::uint8_t { NotRequested, Saved, Failed };
enum class RecoveryFailure : std::uint8_t { None, UnknownOwner, MissingGuard, Journal, Write, Readback };

// C12. The coordinator records preference persistence separately. Its failure
// cannot undo a verified system recovery or clear an outstanding transaction.
struct RecoveryResult {
    std::uint64_t operation{}, lease{};
    RecoveryJournal journal{};
    RecoveryReadback taskbar{}, workspace{};
    PreferenceWrite preference{};
    RecoveryFailure failure{};

    constexpr bool settled() const
    {
        if (!operation || failure != RecoveryFailure::None) return false;
        if (journal == RecoveryJournal::Missing)
            return !lease && taskbar == RecoveryReadback::Unchanged && workspace == RecoveryReadback::Unchanged;
        const auto known = [](RecoveryReadback value) {
            return value >= RecoveryReadback::Unchanged && value <= RecoveryReadback::Relinquished;
        };
        return lease && journal == RecoveryJournal::Retired && known(taskbar) && known(workspace);
    }

    constexpr bool relinquished() const
    {
        return settled() && (taskbar == RecoveryReadback::Relinquished ||
                             workspace == RecoveryReadback::Relinquished);
    }

    constexpr bool recovered() const { return settled() && !relinquished(); }
    constexpr bool matches(std::uint64_t request, std::uint64_t generation) const
    {
        return request && request == operation && generation == lease;
    }
};

} // namespace vitra::i9
