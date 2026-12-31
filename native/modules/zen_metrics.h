// SPDX-License-Identifier: GPL-3.0-only
// From ZenDesktop ab5a07f, dev/widgets/desktop-core.wh.cpp (Lanbo, m417z).
// Source code is published under The GNU General Public License v3.0.
// Modified for Vitra on 2026-12-31: ZcSampleNet, ZcSampleResources and
// ZcScheduleNext consume caller-supplied samples. No collection, window,
// timer or global state. Discard stale rates after a counter reset.
#pragma once
#include <algorithm>
#include <cstdint>
#include <optional>
#include <utility>

namespace vitra::zen {

struct Traffic {
    std::uint64_t tickMs, receivedBytes, sentBytes;
};
struct Rates {
    double downBytesPerSecond, upBytesPerSecond;
};

class NetworkRate {
public:
    std::optional<Rates> sample(Traffic now)
    {
        if (!baseline) {
            baseline = now;
            return {};
        }
        if (now.tickMs <= baseline->tickMs) return {};
        const auto elapsed = now.tickMs - baseline->tickMs;
        if (elapsed < 200) return {}; // Keep the earlier baseline for close samples.
        const auto prior = std::exchange(*baseline, now);
        if (now.receivedBytes < prior.receivedBytes || now.sentBytes < prior.sentBytes)
            return {};
        const double dt = static_cast<double>(elapsed) / 1000.0;
        return Rates{static_cast<double>(now.receivedBytes - prior.receivedBytes) / dt,
                     static_cast<double>(now.sentBytes - prior.sentBytes) / dt};
    }

private:
    std::optional<Traffic> baseline;
};

struct CpuTimes {
    std::uint64_t idle, kernel, user; // As in GetSystemTimes, kernel includes idle.
};

class CpuUsage {
public:
    std::optional<double> sample(CpuTimes now)
    {
        const auto prior = std::exchange(baseline, now);
        if (!prior || now.idle < prior->idle || now.kernel < prior->kernel || now.user < prior->user)
            return {};
        const double total = static_cast<double>(now.kernel - prior->kernel)
                           + static_cast<double>(now.user - prior->user);
        if (total == 0) return {};
        const double busy = 1.0 - static_cast<double>(now.idle - prior->idle) / total;
        return std::clamp(busy * 100.0, 0.0, 100.0);
    }

private:
    std::optional<CpuTimes> baseline;
};

// Clock updates follow wall-time boundaries, with a small allowance for
// early wakeups. An inactive panel has no outstanding refresh request.
inline std::optional<unsigned> nextRefreshMs(unsigned second, unsigned millisecond,
                                              bool clockVisible, bool seconds, bool resourcesVisible)
{
    if ((!clockVisible && !resourcesVisible) || second >= 60 || millisecond >= 1000) return {};
    unsigned ms = clockVisible && seconds ? 1000 - millisecond : (60 - second) * 1000 - millisecond;
    if (resourcesVisible && ms > 2000) ms = 2000 - millisecond;
    return ms + 20;
}

} // namespace vitra::zen
