// WARP only. The borrowed texture below is a generated pattern, never a capture.
#include "last_frame.h"
#include "lens.h"
#include "dock_fade.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>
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
Image draw(Lens& lens, const LastFrame& snapshot, int left, int top, Material material = Material::Clear,
           const VgCmd& params = {})
{
    Geometry g;
    g.scale = 1;
    g.panel = {left, top, left + 320, top + 180};
    require(lens.drawDesktop(g, material, snapshot.get(), params), "desktop presentation failed");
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

void checkMaterial()
{
    for (int hz : {60, 160}) {
        dock::VisibilityFade fade;
        fade.start(true, 0, false, true);
        for (int i = 1; i <= hz / 5; ++i) {
            const auto previous = fade.alpha();
            fade.sample(double(i) / hz, false);
            require(fade.alpha() >= previous, "non-monotonic reveal");
        }
        require(!fade.active() && fade.alpha() == 255, "incomplete reveal");
        fade.start(false, 1, false);
        fade.sample(1.04, false);
        const auto interrupted = fade.alpha();
        fade.start(true, 1.04, false);
        require(interrupted > 1 && interrupted < 255 && fade.alpha() == interrupted, "fade reversal jumped");
        fade.sample(1.05, true);
        require(fade.alpha() == 255 && !fade.active(), "reduced motion left partial opacity");
    }
    Geometry g;
    g.layout(1040, 650, 1.25f);
    VgCmd cmd{};
    cmd.size = sizeof(cmd);
    cmd.blur = 0.4f;
    cmd.transparency = 0.8f;
    cmd.radius = g.radiusDip = 20;
    cmd.refraction = 12;
    cmd.edge = 8;
    cmd.dispersion = 0.4f;
    cmd.highlight = 0.7f;
    cmd.shadow = 0.2f;
    cmd.tint_rgb = 0xff8000;
    const auto p = mapMaterial(g, Material::Clear, cmd);
    auto hidpi = g;
    hidpi.dock = true;
    hidpi.scale = 2;
    const auto dockMaterial = mapMaterial(hidpi, Material::Clear, cmd);
    require(p.dockScale == 0 && dockMaterial.dockScale == 2 &&
            std::abs(dockMaterial.blurLod - p.blurLod - 1) < .001f, "Dock blur must track DPI");
    require(p.radius == 25 && p.radius == g.radius() && p.edge == 10 && p.refract == 15,
            "material DIP conversion diverged from hit testing");
    require(p.blurMix == 1 && std::abs(p.blurLod - 2.8f) < 0.001f &&
            std::abs(p.tintMix - 0.2f) < 0.001f && p.tintA == 1 && p.tintR == 1 &&
            p.tintG == 128.f / 255.f && p.tintB == 0, "incorrect material color or blur mapping");
    require(p.highlight == cmd.highlight && p.shadow == cmd.shadow && p.fade == 0 &&
            p.fromArea._11 == 1 && p.fromArea._22 == 1, "shader defaults overwritten");
    const auto frost = mapMaterial(g, Material::Frost, cmd);
    require(frost.refract == 0 && frost.dispersion == 0 && frost.rippleA == 0 &&
            frost.blurLod == p.blurLod, "frost retained lens distortion");

    g.panel = {0, 0, 200, 100};
    g.scale = 4;
    cmd.radius = 64;
    cmd.edge = 24;
    cmd.refraction = 24;
    cmd.blur = 0.125f;
    cmd.dispersion = 1;
    const auto limited = mapMaterial(g, Material::Clear, cmd);
    require(limited.radius == 50 && limited.edge == 50 && limited.blurMix == 0.5f &&
            limited.refract * (1 + limited.dispersion) < atrium::GlassRenderer::kPad,
            "extreme DPI exceeded the panel or sampling margin");
    cmd.blur = std::numeric_limits<float>::quiet_NaN();
    try {
        mapMaterial(g, Material::Clear, cmd);
        throw std::runtime_error("accepted non-finite material");
    } catch (const std::invalid_argument&) {}
    std::puts("Material mapping: DPI, blur, tint, frost and sample limits passed");
}

void run()
{
    checkMaterial();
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
    VgCmd color{};
    color.size = sizeof(color);
    color.edge = 8;
    color.tint_rgb = 0x22abdf;
    const auto tinted = draw(lens, snapshot, 320, 180, Material::Clear, color)[middle];
    require(tinted.r == 0x22 && tinted.g == 0xab && tinted.b == 0xdf && tinted.a == 255,
            "command tint did not reach the shader");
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
