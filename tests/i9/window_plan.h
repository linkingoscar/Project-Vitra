#pragma once
#include "copy_plan.h"
#include "last_frame.h"
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vector>

extern "C" void i91_register_window_policy();

namespace window_plan {
using Image = std::vector<std::uint32_t>;

inline Image read(const atrium::Gpu& gpu, ID3D11Texture2D* image)
{
    D3D11_TEXTURE2D_DESC desc{};
    image->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    winrt::com_ptr<ID3D11Texture2D> stage;
    winrt::check_hresult(gpu.device->CreateTexture2D(&desc, nullptr, stage.put()));
    gpu.context->CopyResource(stage.get(), image);
    Image out(size_t(desc.Width) * desc.Height);
    D3D11_MAPPED_SUBRESOURCE map{};
    winrt::check_hresult(gpu.context->Map(stage.get(), 0, D3D11_MAP_READ, 0, &map));
    for (UINT i = 0; i < desc.Height; ++i) {
        std::memcpy(out.data() + size_t(i)*desc.Width,
                    static_cast<const BYTE*>(map.pData) + size_t(i)*map.RowPitch, desc.Width*4);
    }
    gpu.context->Unmap(stage.get(), 0);
    return out;
}

// Drive real policy/LastFrame copies without relying on a particular OS's
// coalescing behavior. Every changed source pixel is checked after the copy.
inline void fixtures(const atrium::Gpu& gpu)
{
    using namespace vitra;
    constexpr VgArea frame{0, 0, 96, 64}, view{0, 0, 64, 64};
    constexpr UINT n = 96*64;
    const D3D11_TEXTURE2D_DESC desc{96, 64, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM,
        {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE};
    winrt::com_ptr<ID3D11Texture2D> input;
    winrt::check_hresult(gpu.device->CreateTexture2D(&desc, nullptr, input.put()));
    LastFrame cache;
    Image pixels(n, 0xff213245);
    unsigned redraws{};
    auto check = [&](const char* label, int count, int arrivals, int age,
                     unsigned expected, bool redraw, bool valid) {
        VgDamage d{};
        d.count = count < 0 ? 1u : unsigned(count);
        for (unsigned i = 0; i < d.count && i < VG_DAMAGE_LIMIT; ++i)
            d.areas[i] = {int(i), 12, 1, 1};
        if (count < 0) d.areas[0].x = count == -1 ? -1 : 85;
        if (!singleReport(true, unsigned(arrivals))) d = {};
        if (expected == n) {
            for (auto& p : pixels) p ^= 0x00ffffff;
        } else {
            for (unsigned i = 0; i < expected; ++i) pixels[12*96+d.areas[i].x] ^= 0x0000ffff;
        }
        gpu.context->UpdateSubresource(input.get(), 0, nullptr, pixels.data(), 96*4, 0);
        const auto plan = framePlan(cache.get() != nullptr, age, frame, frame, view, d);
        const auto actual = cache.copy(gpu, input.get(), {}, plan);
        winrt::check_bool(bool(plan.valid) == valid && actual.redraw == redraw &&
                          actual.pixels == expected && read(gpu, cache.get()) == pixels);
        redraws += actual.redraw;
        std::printf("WGC synthetic case=%s valid=%u copy_bytes=%llu redraw=%d parity=1\n",
                    label, plan.valid, actual.pixels*4, int(actual.redraw));
    };
    check("seed", 1, 1, 0, n, true, false);
    check("empty", 0, 1, 1, n, true, false);
    check("one", 1, 1, 999, 1, true, true);
    check("sixteen", 16, 1, 1, 16, true, true);
    check("seventeen", 17, 1, 1, n, true, false);
    check("invalid", -1, 1, 1, n, true, false);
    check("outside-view", -2, 1, 1, 1, false, true);
    check("merged", 1, 2, 1, n, true, false);
    check("missing", 1, 0, 1, n, true, false);
    check("refresh", 1, 1, 1000, n, true, false);
    winrt::check_bool(redraws == 9 && !singleReport(false, 1));
}
} // namespace window_plan
