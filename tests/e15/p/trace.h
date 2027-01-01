#pragma once

#include "layout.h"
#include <chrono>
#include <fstream>
#include <stdexcept>

namespace perf {
using namespace vitra::dock;
using Clock = std::chrono::steady_clock;
using Ms = std::chrono::duration<double, std::milli>;

inline void check(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

struct Tier {
    const char* name;
    int width, height, hz;
    float scale;

    int size() const { return 60 * hz; }
    double period() const { return 1000. / hz; }
    RECT work() const { return {0, 0, width, height - std::lround(43 * scale)}; }
};

inline constexpr Tier tiers[] = {
    {"standard", 2560, 1440, 60, 1.25f}, {"basic", 1920, 1080, 60, 1.f},
    {"smooth", 2560, 1440, 120, 1.25f}, {"high", 3840, 2160, 160, 2.f},
    {"extreme", 3840, 2160, 240, 2.f}, {"cross", 3840, 2160, 120, 2.f}
};

inline Art pins()
{
    Art art;
    art.live = true;
    art.tiles = {{1,L"Files",3},{2,L"Browser",2},{3,L"Notes",1},{4,L"Calculator"},
                 {5,L"Paint",1,true},{6,L"Settings"},{7,L"Terminal",2},{8,L"Monitor",1}};
    return art;
}

// v1: one deterministic sweep every two seconds. Sample (0,60s], never
// advance by an integer number of milliseconds or a runner-dependent tick.
inline double position(Tier t, int step)
{
    const int phase = step % (2 * t.hz);
    return 1. - std::abs(phase - t.hz) / double(t.hz);
}

inline void advance(Art& art, Tier t, int step, bool snap)
{
    const int count = int(art.tiles.size());
    const double x = layout::centerX(0, count, 0, t.scale, art.metrics) +
                     position(t, step) * (count-1) * art.metrics.pitch() * t.scale;
    art.hovered = layout::hit({std::lround(x), std::lround(art.metrics.body()*t.scale/2)}, art, t.scale);
    if (step > t.size()/2 && art.pressed < 0) layout::setPressed(art, 0, false);
    layout::advance(art, t.scale, x, t.period(), false, snap);
}

inline std::ofstream csv(const char* file, const char* columns)
{
    std::ofstream out(file);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.precision(12);
    out << columns << '\n';
    return out;
}
} // namespace perf
