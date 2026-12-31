#pragma once
#include "motion.h"

namespace vitra::dock {
// Sample absolute time, so a coalesced vblank or reversal never adds a
// frame's worth of motion. Hidden and protected states bypass this entirely.
class VisibilityFade {
    double began{}, duration{};
    float from{1}, to{1};
public:
    float level{1};
    bool active() const { return level != to; }
    bool hiding() const { return to == 0; }
    void start(bool show, double now, bool reduced, bool fromHidden = false)
    {
        if (fromHidden) level = 0;
        from = level;
        to = show ? 1.f : 0.f;
        began = now;
        duration = (show ? .145 : .105) * std::abs(to - from);
        if (reduced) level = to;
    }
    void sample(double now, bool reduced)
    {
        if (!active()) return;
        if (reduced || now >= began + duration) level = to;
        else level = from + (to - from) * atrium::motion::EaseOut(float((now - began) / duration));
    }
    unsigned char alpha() const { return static_cast<unsigned char>(1 + std::lround(level * 254)); }
};
} // namespace vitra::dock
