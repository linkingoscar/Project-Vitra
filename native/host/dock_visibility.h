#pragma once
#include "vitra_visibility.h"
#include <atomic>

// UI owns the activity flags. Rust may retract only for that exact generation.
// Showing the Dock is always possible locally, even during a slow settings write.
struct DockVisibility {
    std::atomic<uint32_t> sample{VG_DOCK_BLOCKED};
    std::atomic<uint32_t> retractFor{};
    std::atomic<bool> saveFailed{};

    uint32_t mode() const { return sample.load() & VG_DOCK_MODE; }

    uint32_t update(uint32_t mask, uint32_t flags)
    {
        auto prev = sample.load();
        for (;;) {
            if ((prev & mask) == flags) return prev;
            const auto next = ((prev + 32u) & ~mask) | flags;
            if (sample.compare_exchange_weak(prev, next)) return next;
        }
    }

    void select(uint32_t value) { update(VG_DOCK_MODE | VG_DOCK_NEAR, value | VG_DOCK_NEAR); }
    bool activity(uint32_t flags)
    {
        const auto current = update(VG_DOCK_NEAR | VG_DOCK_MAXIMIZED | VG_DOCK_BLOCKED, flags);
        return (current & VG_DOCK_MODE) && !(current & (VG_DOCK_BLOCKED | VG_DOCK_NEAR)) &&
               current == retractFor.load();
    }
};
