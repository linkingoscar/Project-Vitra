// WARP and synthetic pixels only. No live windows, icons, or capture sessions.
#include "art.h"
#include "backdrop.h"
#include "layout.h"
#include "lens.h"
#include "theme.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <fstream>
#include <objidl.h>
#include <stdexcept>

using std::max;
using std::min;
#include <gdiplus.h>

namespace {
using namespace vitra;
using namespace vitra::dock;
using Image = std::vector<std::uint32_t>;

constexpr int width = 780, height = 470;
constexpr float scale = 1.25f;

void require(bool pass, const char* reason)
{
    if (!pass) throw std::runtime_error(reason);
}

void over(Image& out, int x, int y, int w, int h, const void* pixels, UINT stride)
{
    require(x >= 0 && y >= 0 && x + w <= width && y + h <= height, "preview bounds");
    for (int row = 0; row < h; ++row) {
        const auto* src = static_cast<const BYTE*>(pixels) + stride * row;
        auto* dst = reinterpret_cast<BYTE*>(&out[(y + row) * width + x]);
        for (int col = 0; col < w; ++col, src += 4, dst += 4) {
            for (int c = 0; c < 3; ++c)
                dst[c] = BYTE(std::min(255, src[c] + (dst[c] * (255 - src[3]) + 127) / 255));
            dst[3] = 255;
        }
    }
}

void glass(Lens& lens, ID3D11Texture2D* grid, const layout::Placement& p, Image& out)
{
    Geometry g;
    g.scale = p.dpi;
    g.dock = true;
    g.radiusDip = 27;
    g.panel = p.panel;
    const VgCmd clear{sizeof(VgCmd), VG_SYNC, 1, 1, VG_ALLOW, VG_CLEAR,
                      .895f, .045f, 19.f, .84f, .17f, 27.f, 21.f, .5f, theme::glassTint(0xadd6ff)};
    require(lens.drawDesktop(g, Material::Clear, grid, clear), "glass present");
    const auto r = surfaceBounds(g);
    auto* target = lens.offscreen();
    require(target != nullptr, "no WARP texture");
    D3D11_TEXTURE2D_DESC desc{};
    target->GetDesc(&desc);
    require(desc.Width == UINT(r.right - r.left) && desc.Height == UINT(r.bottom - r.top) &&
            desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM, "Dock swap-chain dimensions");
    desc.BindFlags = desc.MiscFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    const auto& gpu = lens.gpu();
    winrt::com_ptr<ID3D11Texture2D> stage;
    winrt::check_hresult(gpu.device->CreateTexture2D(&desc, nullptr, stage.put()));
    gpu.context->CopyResource(stage.get(), target);
    D3D11_MAPPED_SUBRESOURCE map{};
    winrt::check_hresult(gpu.context->Map(stage.get(), 0, D3D11_MAP_READ, 0, &map));
    over(out, r.left, r.top, desc.Width, desc.Height, map.pData, map.RowPitch);
    Image direct(size_t(desc.Width) * desc.Height);
    for (UINT y = 0; y < desc.Height; ++y)
        std::memcpy(direct.data() + size_t(y) * desc.Width, static_cast<BYTE*>(map.pData) + y * map.RowPitch,
                    desc.Width * 4);
    gpu.context->Unmap(stage.get(), 0);
    // A/B against the old cached path with exactly the same GPU and input.
    using Renderer = atrium::GlassRenderer;
    Renderer old(Renderer::Offscreen{}, gpu, desc.Width, desc.Height, true, true);
    old.UpdateBackdrop(grid, r.left, r.top);
    int overlays{};
    require(old.Present(mapMaterial(g, Material::Clear, clear), [&](auto*) { ++overlays; }) &&
            overlays == 1, "legacy overlay comparison");
    gpu.context->CopyResource(stage.get(), old.OffscreenTarget());
    winrt::check_hresult(gpu.context->Map(stage.get(), 0, D3D11_MAP_READ, 0, &map));
    bool equal = true;
    for (UINT y = 0; y < desc.Height; ++y)
        equal &= !std::memcmp(direct.data() + size_t(y) * desc.Width,
                              static_cast<BYTE*>(map.pData) + y * map.RowPitch, desc.Width * 4);
    gpu.context->Unmap(stage.get(), 0);
    require(equal, "direct Dock surface differs from cached overlay");
    std::printf("Dock WARP A/B: identical BGRA, bypassed overlay copy of %llu bytes per presentation\n",
                static_cast<unsigned long long>(direct.size() * 4));
    // Compare paired, warmed-up offscreen presents. Alternate order to
    // reduce startup bias, synchronizing both paths with the same readback.
    // Timing is diagnostic only. A shared WARP runner is not a GPU benchmark.
    Renderer plain(Renderer::Offscreen{}, gpu, desc.Width, desc.Height, false, true, false);
    const auto params = mapMaterial(g, Material::Clear, clear);
    auto sharp = params;
    sharp.blurMix = 0;
    sharp.dispersion = 0;
    plain.UpdateBackdrop(grid, r.left, r.top);
    require(plain.Present(sharp, {}) && plain.Present(params, {}), "static sharp-to-blur edit failed");
    gpu.context->CopyResource(stage.get(), plain.OffscreenTarget());
    winrt::check_hresult(gpu.context->Map(stage.get(), 0, D3D11_MAP_READ, 0, &map));
    bool refreshed = true;
    for (UINT y = 0; y < desc.Height; ++y)
        refreshed &= !std::memcmp(direct.data() + size_t(y) * desc.Width,
                                  static_cast<BYTE*>(map.pData) + y * map.RowPitch, desc.Width * 4);
    gpu.context->Unmap(stage.get(), 0);
    require(refreshed, "deferred mip chain stale after sharp-to-blur edit");
    std::puts("Dock static blur: deferred mip chain matched fresh render");
    using Clock = std::chrono::steady_clock;
    using Paint = std::function<void(ID2D1DeviceContext2*)>;
    const Paint noop = [](auto*) {};
    const auto sample = [&](Renderer& renderer, const Paint& paint) {
        auto begin = Clock::now();
        renderer.UpdateBackdrop(grid, r.left, r.top);
        require(renderer.Present(params, paint), "WARP sample failed");
        gpu.context->CopyResource(stage.get(), renderer.OffscreenTarget());
        winrt::check_hresult(gpu.context->Map(stage.get(), 0, D3D11_MAP_READ, 0, &map));
        gpu.context->Unmap(stage.get(), 0);
        return std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
    };
    std::array<double, 15> cached{}, uncached{};
    for (int i = -3; i < int(cached.size()); ++i) {
        double a{}, b{};
        if (i % 2) a = sample(old, noop);
        b = sample(plain, {});
        if (!(i % 2)) a = sample(old, noop);
        if (i >= 0) { cached[i] = a; uncached[i] = b; }
    }
    require(!plain.ReadbackPending(), "Dock retained an unused echo comparison");
    std::sort(cached.begin(), cached.end());
    std::sort(uncached.begin(), uncached.end());
    std::printf("Dock WARP A/B: 15 pairs incl. readback, median cached %.3f ms, direct %.3f ms\n",
                cached[7], uncached[7]);
}

void icons(const Art& art, const layout::Placement& p, Image& out)
{
    const int bar = p.panel.right - p.panel.left, overlay = layout::overlayHeight(p.dpi);
    require(p.count == int(art.tiles.size()) && p.dpi == scale && bar == 580 && overlay == 193,
            "unexpected 125% preview layout");
    Image layer(bar * overlay);
    paintArt(layer.data(), bar, overlay, p.dpi, art);
    require(!layer.front() && !layer.back() && !layer[(overlay - 1) * bar], "opaque edge on Dock");
    int last = 0;
    for (int i = 0; i <= int(art.tiles.size()); ++i) {
        const RECT r = tileRect(i, bar, overlay, p.dpi, art);
        require(r.left >= last && r.right <= bar && r.top > 0 && r.bottom < overlay,
                "overlapping or clipped tile");
        const auto mid = (r.top + r.bottom) / 2 * bar + (r.left + r.right) / 2;
        require(layer[mid] >> 24, "missing tile artwork");
        last = r.right;
    }
    const auto end = layer.begin() + 60 * bar;
    const bool bubble = std::any_of(layer.begin(), end, [](auto pixel) { return pixel >> 24; });
    require(bubble == (art.hovered >= 0), "incorrect tooltip visibility");
    over(out, p.panel.left, p.panel.bottom - overlay, bar, overlay, layer.data(), bar * 4);
}

void save(const Image& image)
{
    BITMAPINFOHEADER header{sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB, width * height * 4};
    BITMAPFILEHEADER file{};
    file.bfType = 0x4d42;
    file.bfOffBits = sizeof(file) + sizeof(header);
    file.bfSize = file.bfOffBits + header.biSizeImage;
    std::ofstream out("dock-preview.bmp", std::ios::binary);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out.write(reinterpret_cast<const char*>(&file), sizeof(file));
    out.write(reinterpret_cast<const char*>(&header), sizeof(header));
    out.write(reinterpret_cast<const char*>(image.data()), header.biSizeImage);
    out.close();
}

void run()
{
    Lens lens(nullptr, nullptr);
    Image output = makeBackdrop(width, height, scale);
    const D3D11_TEXTURE2D_DESC desc{width, height, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM,
                                    {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE};
    const D3D11_SUBRESOURCE_DATA data{output.data(), width * 4, 0};
    winrt::com_ptr<ID3D11Texture2D> grid;
    winrt::check_hresult(lens.gpu().device->CreateTexture2D(&desc, &data, grid.put()));

    Art art;
    art.live = true;
    art.tiles = {{1, L"文件资源管理器", 1}, {2, L"浏览器", 1, true}, {3, L"记事本", 2},
                 {4, L"计算器"}, {5, L"画图"}, {6, L"设置"}};
    const int count = int(art.tiles.size());
    const auto idle = layout::place({0, 0, width, 225}, scale, count, 0);
    const auto hover = layout::place({0, 213, width, 438}, scale, count, 0);
    glass(lens, grid.get(), idle, output);
    icons(art, idle, output);

    const int bar = idle.panel.right - idle.panel.left, overlay = layout::overlayHeight(idle.dpi);
    const auto before = tileRect(2, bar, overlay, scale, art);
    const LONG x = std::lround(layout::centerX(2, count, bar, scale));
    art.hovered = layout::hit({x, 50}, art, scale);
    require(art.hovered == 2, "notebook pointer missed");
    for (int i = 0; layout::advance(art, scale, x, 16, false); ++i)
        require(i < 30, "hover animation did not stop");
    const auto after = tileRect(2, bar, overlay, scale, art);
    const auto adjacent = tileRect(3, bar, overlay, scale, art);
    require(after.top < before.top && after.right - after.left > before.right - before.left,
            "hover did not raise and enlarge the selected icon");
    require(adjacent.top > after.top && adjacent.top < before.top, "continuous wave missed neighbour");
    theme::select(1);
    require(theme::colors().contrast || theme::glassTint(0xadd6ff) == 0x10192fu, "dark glass tint was ignored");
    glass(lens, grid.get(), hover, output);
    icons(art, hover, output);
    theme::select(0);
    require(theme::colors().contrast || theme::glassTint(0xadd6ff) == 0xadd6ff, "light glass tint was not restored");
    save(output);
    std::puts("Dock at 125% DPI: WARP glass, alpha, resting and hover layouts passed");
}
} // namespace

int main()
{
    Gdiplus::GdiplusStartupInput setup;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token, &setup, nullptr) != Gdiplus::Ok) return 1;
    int result = 1;
    try {
        winrt::init_apartment();
        run();
        winrt::uninit_apartment();
        result = 0;
    } catch (const winrt::hresult_error& error) {
        std::fprintf(stderr, "Dock preview HRESULT 0x%08X\n", static_cast<unsigned>(error.code()));
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Dock preview: %s\n", error.what());
    }
    Gdiplus::GdiplusShutdown(token);
    return result;
}
