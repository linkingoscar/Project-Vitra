// WARP only. The borrowed texture below is a generated pattern, never a capture.
#include "last_frame.h"
#include "lens.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace {
using namespace vitra;
struct Pixel { std::uint8_t b, g, r, a; };
static_assert(sizeof(Pixel) == 4);
using Image = std::vector<Pixel>;
constexpr int width = 640, height = 360;

void require(bool pass, const char* reason)
{
    if (!pass) throw std::runtime_error(reason);
}

// Read just the panel body, excluding its shadow and margin.
Image draw(Lens& lens, const LastFrame& snapshot, int left, int top, Material material = Material::Clear)
{
    Geometry g;
    g.scale = 1;
    g.panel = {left, top, left + 320, top + 180};
    require(lens.drawDesktop(g, material, snapshot.get()), "desktop presentation failed");
    const auto& gpu = lens.gpu();
    const RECT bounds = surfaceBounds(g);
    const UINT x = left - bounds.left, y = top - bounds.top;
    const D3D11_BOX box{x, y, 0, x + 320, y + 180, 1};
    const D3D11_TEXTURE2D_DESC desc{320, 180, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0},
                                   D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ};
    winrt::com_ptr<ID3D11Texture2D> read;
    winrt::check_hresult(gpu.device->CreateTexture2D(&desc, nullptr, read.put()));
    gpu.context->CopySubresourceRegion(read.get(), 0, 0, 0, 0, lens.offscreen(), 0, &box);
    Image image(320 * 180);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    winrt::check_hresult(gpu.context->Map(read.get(), 0, D3D11_MAP_READ, 0, &mapped));
    for (int row = 0; row < 180; ++row)
        std::memcpy(&image[row * 320], static_cast<const BYTE*>(mapped.pData) + row * mapped.RowPitch,
                    320 * sizeof(Pixel));
    gpu.context->Unmap(read.get(), 0);
    return image;
}

int contrast(const Image& image)
{
    int low = 255, high = 0;
    for (int x = 60; x < 260; ++x) {
        const int v = image[90 * 320 + x].g;
        low = std::min(low, v);
        high = std::max(high, v);
    }
    return high - low;
}

void run()
{
    Lens lens(nullptr, nullptr);
    const auto& gpu = lens.gpu();
    LastFrame snapshot;
    require(!snapshot.get(), "new session has stale content");
    const D3D11_TEXTURE2D_DESC desc{width, height, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM,
                                   {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE};
    winrt::com_ptr<ID3D11Texture2D> pool;
    winrt::check_hresult(gpu.device->CreateTexture2D(&desc, nullptr, pool.put()));
    Image frame(width * height);
    const auto refill = [&](auto pattern) {
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
                frame[y * width + x] = pattern(x, y);
        gpu.context->UpdateSubresource(pool.get(), 0, nullptr, frame.data(), width * sizeof(Pixel), 0);
    };
    refill([](int x, int y) {
        return y >= 180 ? Pixel{255, 0, 0, 255} :
               x >= 320 ? Pixel{0, 255, 0, 255} : Pixel{0, 0, 255, 255};
    });
    snapshot.copy(gpu, pool.get());
    auto* allocation = snapshot.get();
    require(allocation && allocation != pool.get(), "retained a borrowed texture");

    // The pool reuses its only buffer. Moving the panel must still crop the previous frame.
    refill([](int x, int y) {
        return ((x / 4 + y / 4) % 2) ? Pixel{255, 255, 255, 255} : Pixel{0, 0, 0, 255};
    });
    constexpr int middle = 90 * 320 + 160;
    const auto first = draw(lens, snapshot, 0, 0);
    const auto right = draw(lens, snapshot, 320, 0);
    const auto bottom = draw(lens, snapshot, 320, 180);
    require(first[middle].r > 225 && first[middle].g < 45 && right[middle].g > 225 &&
            right[middle].b < 45 && bottom[middle].b > 225 && bottom[middle].r < 45,
            "desktop crop did not follow both axes of a static frame");
    const auto status = first[28 * 320 + 30];
    require(status.g > 200 && status.b > 160 && status.r < 140, "missing capture indicator");
    const auto corner = draw(lens, snapshot, -96, -96)[64 * 320 + 64];
    require(corner.r > 225 && corner.b < 45, "off-monitor sample did not clamp to source");

    snapshot.copy(gpu, pool.get());
    pool = nullptr;
    require(snapshot.get() == allocation, "cache allocation changed on same-size frame");
    const auto sharp = contrast(draw(lens, snapshot, 320, 180));
    const auto blurred = contrast(draw(lens, snapshot, 320, 180, Material::Frost));
    std::printf("Desktop WARP contrast after source update: clear=%d frost=%d\n", sharp, blurred);
    require(sharp > 130 && blurred < 25, "stationary lens did not follow new content or blur it");
    snapshot.clear();
    require(!snapshot.get(), "cache survived session reset");
    try {
        lens.drawDesktop(Geometry{}, Material::Clear, snapshot.get());
        throw std::runtime_error("attempted to present a stale frame after reset");
    } catch (const std::logic_error&) {}
}
} // namespace

int main()
{
    try {
        winrt::init_apartment();
        run();
        winrt::uninit_apartment();
        return 0;
    } catch (const winrt::hresult_error& error) {
        std::fprintf(stderr, "Desktop WARP HRESULT 0x%08X\n", static_cast<unsigned>(error.code()));
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Desktop WARP: %s\n", error.what());
    }
    return 1;
}
