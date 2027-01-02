#pragma once

#include "../../native/i9/recovery.h"
#include <initializer_list>
#include <stdexcept>

inline void checkRecovery()
{
    using namespace vitra::i9;
    using Read = RecoveryReadback;
    const RecoveryResult empty{1, 0, RecoveryJournal::Missing, Read::Unchanged, Read::Unchanged};
    if (RecoveryResult{}.settled() || !empty.recovered() || !empty.matches(1, 0))
        throw std::runtime_error("C12: an unprobed journal differs from a confirmed empty profile");
    const RecoveryResult restored{2, 51, RecoveryJournal::Retired, Read::Restored, Read::Restored};
    if (!restored.recovered() || !restored.matches(2, 51) || restored.matches(1, 51) || restored.matches(2, 50))
        throw std::runtime_error("C12: stale recovery operation or lease");
    auto receipt = restored;
    receipt.preference = PreferenceWrite::Failed;
    if (!receipt.recovered()) throw std::runtime_error("C12: failed preference save masked successful readback");
    receipt.taskbar = Read::Relinquished;
    if (!receipt.relinquished() || receipt.recovered())
        throw std::runtime_error("C12: external edit acknowledged as our write");
    receipt = restored;
    receipt.preference = PreferenceWrite::Saved;
    for (auto problem : {RecoveryFailure::UnknownOwner, RecoveryFailure::MissingGuard, RecoveryFailure::Journal,
                         RecoveryFailure::Write, RecoveryFailure::Readback}) {
        receipt.failure = problem;
        if (receipt.settled()) throw std::runtime_error("C12: saved preference masked failed recovery");
    }
    receipt = restored;
    for (auto journal : {RecoveryJournal::Missing, RecoveryJournal::Pending, RecoveryJournal::Failed}) {
        receipt.journal = journal;
        if (receipt.settled()) throw std::runtime_error("C12: missing proof of retirement");
    }
    for (auto field : {&RecoveryResult::taskbar, &RecoveryResult::workspace}) {
        receipt = restored;
        receipt.*field = Read::Unknown;
        if (receipt.settled()) throw std::runtime_error("C12: incomplete system readback");
    }
    for (auto field : {&RecoveryResult::operation, &RecoveryResult::lease}) {
        receipt = restored;
        receipt.*field = 0;
        if (receipt.settled()) throw std::runtime_error("C12: incomplete recovery identity");
    }
}
