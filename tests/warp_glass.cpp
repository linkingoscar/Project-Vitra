// Synthetic BGRA textures only. No HWND, capture session or external test runtime.
#include "render/glass_renderer.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <type_traits>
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
using HalfPixel = std::array<std::uint16_t, 4>;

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

    template<class Texel>
    Image render(const std::vector<Texel>& source, const GlassParams& params,
                 int x = pad, int y = pad, float sdrWhiteScale = 1.0f)
    {
        static_assert(std::is_same_v<Texel, Pixel> || std::is_same_v<Texel, HalfPixel>);
        require(source.size() == sourceWidth * sourceHeight, "invalid synthetic source size");
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = sourceWidth;
        desc.Height = sourceHeight;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = std::is_same_v<Texel, Pixel> ? DXGI_FORMAT_B8G8R8A8_UNORM : DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA data{source.data(), sourceWidth * sizeof(Texel), 0};
        winrt::com_ptr<ID3D11Texture2D> texture;
        winrt::check_hresult(gpu.device->CreateTexture2D(&desc, &data, texture.put()));
        renderer.UpdateBackdrop(texture.get(), x, y, sdrWhiteScale);
        require(renderer.HasBackdrop() && renderer.Present(params, {}) && !renderer.LastPresentBusy()
                    && renderer.HasPresented(), "offscreen presentation failed");

        // A blocking staging read is the synchronization point for these tests only.
        Image result(width * height);
        gpu.context->CopyResource(staging.get(), renderer.OffscreenTarget());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        winrt::check_hresult(gpu.context->Map(staging.get(), 0, D3D11_MAP_READ, 0, &mapped));
        const auto* bytes = static_cast<const std::uint8_t*>(mapped.pData);
        for (int row = 0; row < height; ++row)
            std::memcpy(result.data() + row * width, bytes + row * mapped.RowPitch, width * sizeof(Pixel));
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

    // A nonzero wave selects the full PS instead of PSBasic, extending the top edge.
    auto wave = base;
    wave.waveX = width / 2;
    wave.waveWidth = 32;
    wave.waveHeight = 6;
    const auto lifted = fixture.render(source, wave);
    constexpr int crest = 9 * width + width / 2;
    std::printf("Wave crest alpha: flat=%d, lifted=%d\n", solid[crest].a, lifted[crest].a);
    require(solid[crest].a < 128 && lifted[crest].a == 255, "missing wave crest");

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

    // The top and left 40 px extend beyond the source. Distinguish both borders
    // from the interior and from the previous frame left in the ROI texture.
    std::fill(source.begin(), source.end(), black);
    for (int y = 0; y < sourceHeight; ++y)
        source[y * sourceWidth] = color;
    std::fill_n(source.begin(), sourceWidth, white);
    const auto clipped = fixture.render(source, base, -40, -40);
    require(clipped[32 * width + 32] == white && clipped[32 * width + 128] == white &&
            clipped[48 * width + 32] == color && clipped[48 * width + 128] == black,
            "off-monitor corner or edge failed to clamp");
    std::puts("Edge extension: corner, row, column and interior matched");

    // IEEE 754 binary16 RGBA = (2, 1, 0, 1). A white scale of 2 should yield
    // linear (1, 0.5, 0), i.e. sRGB (255, 188, 0) after normalization.
    const std::vector<HalfPixel> hdr(sourceWidth * sourceHeight, HalfPixel{0x4000, 0x3c00, 0, 0x3c00});
    const auto sdr = fixture.render(hdr, base, pad, pad, 2.0f)[height / 2 * width + width / 2];
    std::printf("FP16 to SDR center BGRA=(%d,%d,%d,%d)\n", sdr.b, sdr.g, sdr.r, sdr.a);
    require(sdr.b == 0 && std::abs(sdr.g - 188) <= 1 && sdr.r == 255 && sdr.a == 255,
            "incorrect FP16 normalization or channel order");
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
