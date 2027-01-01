#pragma once
#include "e15/g/time_view.h"
#include <cstdio>
#include <stdexcept>

namespace fixture {
using namespace vitra::e15::g;

inline void check(bool ok, const char* reason)
{
    if (!ok) throw std::runtime_error(reason);
}

struct Host : TimeHost {
    Reading sample{};
    Wake wake{};
    mutable unsigned reads{};
    unsigned arms{}, stops{};

    Reading read() const override { ++reads; return sample; }
    void replaceWake(Wake next) override
    {
        wake = next;
        if (next.token) ++arms;
        else ++stops;
    }
    void set(WORD y, WORD m, WORD d, WORD h = 0, WORD min = 0, WORD sec = 0, WORD ms = 0)
    {
        sample.local = sample.utc = SYSTEMTIME{y, m, 0, d, h, min, sec, ms};
    }
};

inline Face surface(int w, int h, float scale = 1.f)
{
    Face face;
    face.confirmed = true;
    auto& g = face.geometry;
    g.area = {-1920, -200, 0, 850};
    g.scale = scale;
    g.panel = {-1800, -152, -1800 + w, -152 + h};
    g.radiusDip = 27;
    return face;
}
} // namespace fixture
