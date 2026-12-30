// Synthetic BGRA textures only. No HWND, capture session or external test runtime.
#include "render/glass_renderer.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace {
using atrium::GlassParams;
using atrium::GlassRenderer;

constexpr int width = 256, height = 96, pad = GlassRenderer::kPad;
constexpr int sourceWidth = width + 2 * pad, sourceHeight = height + 2 * pad;

struct Pixel {
    std::uint8_t b, g, r, a;
    bool operator==(const Pixel&) const = default;
};
static_assert(sizeof(Pixel) == 4);
using Image = std::vector<Pixel>;

void require(bool passed, const char* message)
{
    if (!passed)
        throw std::runtime_error(message);
}

class Fixture {
    atrium::Gpu gpu = atrium::Gpu::ForWarp();
    GlassRenderer renderer{GlassRenderer::Offscreen{}, gpu, width, height, false};
    winrt::com_ptr<ID3D11Texture2D> staging;

public:
    Fixture()
    {
        D3D11_TEXTURE2D_DESC desc{};
        renderer.OffscreenTarget()->GetDesc(&desc);
        require(desc.Width == width && desc.Height == height && desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM,
                "unexpected offscreen target");
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        winrt::check_hresult(gpu.device->CreateTexture2D(&desc, nullptr, staging.put()));
    }

    Image render(const Image& source, const GlassParams& params)
    {
        require(source.size() == sourceWidth * sourceHeight, "invalid synthetic source size");
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = sourceWidth;
        desc.Height = sourceHeight;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA data{source.data(), sourceWidth * sizeof(Pixel), 0};
        winrt::com_ptr<ID3D11Texture2D> texture;
        winrt::check_hresult(gpu.device->CreateTexture2D(&desc, &data, texture.put()));
        renderer.UpdateBackdrop(texture.get(), pad, pad);
        require(renderer.HasBackdrop() && renderer.Present(params, {}) && !renderer.LastPresentBusy()
                    && renderer.HasPresented(), "offscreen presentation failed");

        // A blocking staging read is the synchronization point for these tests only.
        Image result(width * height);
        gpu.context->CopyResource(staging.get(), renderer.OffscreenTarget());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        winrt::check_hresult(gpu.context->Map(staging.get(), 0, D3D11_MAP_READ, 0, &mapped));
        const auto* bytes = static_cast<const std::uint8_t*>(mapped.pData);
        for (int y = 0; y < height; ++y)
            std::memcpy(result.data() + y * width, bytes + y * mapped.RowPitch, width * sizeof(Pixel));
        gpu.context->Unmap(staging.get(), 0);
        for (const auto p : result)
            require(std::max({p.b, p.g, p.r}) <= p.a, "invalid premultiplied alpha");
        return result;
    }

    bool changed()
    {
        const auto start = GetTickCount64();
        do {
            if (auto comparison = renderer.Poll())
                return comparison->changed;
            Sleep(1);
        } while (GetTickCount64() - start < 2000);
        throw std::runtime_error("timed out waiting for background comparison");
    }
};

int lumaRange(const Image& image)
{
    int low = 255, high = 0;
    for (int y = 28; y < height - 28; ++y) {
        for (int x = 32; x < width - 32; ++x) {
            const Pixel p = image[y * width + x];
            const int luma = (2126 * p.r + 7152 * p.g + 722 * p.b) / 10000;
            low = std::min(low, luma);
            high = std::max(high, luma);
        }
    }
    return high - low;
}

void run()
{
    Fixture fixture;
    GlassParams base{};
    base.inset = 12;
    base.radius = 18;
    base.edge = 14;
    base.shadow = 0.4f;
    base.tintA = 1;
    base.lightY = -1;
    constexpr Pixel color{40, 120, 200, 255};
    Image source(sourceWidth * sourceHeight, color);
    const Image solid = fixture.render(source, base);
    const auto center = solid[height / 2 * width + width / 2];
    std::printf("WARP %dx%d center BGRA=(%d,%d,%d,%d)\n", width, height, center.b, center.g, center.r, center.a);
    require(center == color, "unexpected center color");
    for (int x = 0; x < width; ++x)
        require(!solid[x].a && !solid[(height - 1) * width + x].a, "top or bottom shadow clipped");
    for (int y = 0; y < height; ++y)
        require(!solid[y * width].a && !solid[y * width + width - 1].a, "left or right shadow clipped");
    require(solid[87 * width + width / 2].a > 0, "missing drop shadow");

    fixture.render(source, base);
    const bool repeated = fixture.changed();
    source[(pad + height / 2) * sourceWidth + pad + width / 2].b ^= 1;
    fixture.render(source, base);
    const bool edited = fixture.changed();
    std::printf("Background changed: repeat=%d, one-bit edit=%d\n", repeated, edited);
    require(!repeated && edited, "background comparison failed");

    // The step intersects the left lens rim. Isolate refraction before enabling dispersion.
    constexpr Pixel black{0, 0, 0, 255}, white{255, 255, 255, 255};
    for (int y = 0; y < sourceHeight; ++y)
        for (int x = 0; x < sourceWidth; ++x)
            source[y * sourceWidth + x] = x < pad + 20 ? black : white;
    const auto flat = fixture.render(source, base);
    auto lens = base;
    lens.refract = 12;
    const auto mono = fixture.render(source, lens);
    lens.dispersion = 0.8f;
    const auto dispersed = fixture.render(source, lens);
    int spread = 0, shifted = 0, separation = 0;
    for (const auto p : mono)
        spread = std::max(spread, std::max({p.r, p.g, p.b}) - std::min({p.r, p.g, p.b}));
    for (int y = 30; y < 66; ++y) {
        for (int x = 12; x < 28; ++x) {
            const int i = y * width + x;
            shifted += flat[i].g < 32 && mono[i].g > 224;
            separation = std::max(separation, std::abs(dispersed[i].r - dispersed[i].b));
        }
    }
    std::printf("Refraction shifted=%d, mono spread=%d, dispersion R-B=%d\n", shifted, spread, separation);
    require(shifted > 0, "step did not move in the refracting rim");
    require(spread <= 1 && separation > 10, "dispersion on/off mismatch");

    for (int y = 0; y < sourceHeight; ++y)
        for (int x = 0; x < sourceWidth; ++x)
            source[y * sourceWidth + x] = ((x / 4 + y / 4) % 2) ? white : black;
    const int sharp = lumaRange(fixture.render(source, base));
    auto frost = base;
    frost.blurMix = 1;
    frost.blurLod = 3;
    const int blurred = lumaRange(fixture.render(source, frost));
    std::printf("Checkerboard luma range: sharp=%d, blurred=%d\n", sharp, blurred);
    require(sharp > 200 && blurred < 25, "checkerboard contrast did not collapse with blur");
}
} // namespace

int main()
{
    try {
        winrt::init_apartment();
        run();
        winrt::uninit_apartment();
        return EXIT_SUCCESS;
    } catch (const winrt::hresult_error& e) {
        std::fprintf(stderr, "WARP failure: HRESULT 0x%08X\n", static_cast<unsigned>(e.code()));
    } catch (const std::exception& e) {
        std::fprintf(stderr, "WARP failure: %s\n", e.what());
    }
    return EXIT_FAILURE;
}
