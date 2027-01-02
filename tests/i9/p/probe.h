#pragma once

#include "e15/g/timing.h"

namespace i91 {
using vitra::e15::g::Stage;
using vitra::e15::g::GpuTimer;
using vitra::e15::g::CpuTimes;
using vitra::e15::g::nowUs;
enum class Region { roi, edge };
struct Probe {
    GpuTimer* timer{};
    CpuTimes cpu;
    uint64_t roiBytes{}, edgeBytes{}, mipCount{}, levels{};
};
// One renderer on one thread. No I/O or synchronization in the observer.
inline thread_local Probe* active{};

struct Span {
    Stage stage;
    uint64_t start{};
    explicit Span(Stage part) : stage(part)
    {
        if (!active) return;
        start = nowUs();
        if (active->timer) active->timer->mark(stage, false);
    }
    ~Span()
    {
        if (!active) return;
        if (active->timer) active->timer->mark(stage, true);
        active->cpu.record(stage, start, nowUs());
    }
};

inline void transfer(const D3D11_BOX& box, Region region)
{
    if (!active) return;
    auto& bytes = region == Region::roi ? active->roiBytes : active->edgeBytes;
    bytes += uint64_t(box.right-box.left) * (box.bottom-box.top) * 4;
}

inline void mips(ID3D11Texture2D* texture)
{
    if (!active) return;
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    ++active->mipCount;
    active->levels = desc.MipLevels;
}
} // namespace i91
