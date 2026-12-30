// Exercise the real demo lens without creating a window or sampling the desktop.
#include "backdrop.h"
#include "chrome.h"
#include "desktop_chrome.h"
#include "geometry.h"
#include "lens.h"
#include "render/gpu.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace {
using namespace vitra;
using Image = std::vector<std::uint32_t>;
constexpr int width = 1040, height = 650;

void require(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

// Compose the premultiplied DComp surface over the same scene used for refraction.
Image draw(Lens& lens, const Geometry& g, const Image& background,
           ID3D11Texture2D* desktop = nullptr, Material material = Material::Clear)
{
    require(desktop ? lens.drawDesktop(g, material, desktop) : lens.draw(g, material),
            "lens presentation failed");
    auto* texture = lens.offscreen();
    require(texture != nullptr, "missing WARP target");
    const RECT bounds = surfaceBounds(g);
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    require(desc.Width == UINT(bounds.right - bounds.left) && desc.Height == UINT(bounds.bottom - bounds.top) &&
            desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM, "unexpected lens bounds or format");
    desc.BindFlags = desc.MiscFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    winrt::com_ptr<ID3D11Texture2D> staging;
    const auto& gpu = lens.gpu();
    winrt::check_hresult(gpu.device->CreateTexture2D(&desc, nullptr, staging.put()));
    Image result = background;
    gpu.context->CopyResource(staging.get(), texture);
    D3D11_MAPPED_SUBRESOURCE map{};
    winrt::check_hresult(gpu.context->Map(staging.get(), 0, D3D11_MAP_READ, 0, &map));
    for (int y = std::max(0L, bounds.top); y < std::min<LONG>(height, bounds.bottom); ++y) {
        const auto* row = static_cast<const std::uint8_t*>(map.pData) + (y - bounds.top) * map.RowPitch;
        for (int x = std::max(0L, bounds.left); x < std::min<LONG>(width, bounds.right); ++x) {
            const auto* src = row + 4 * (x - bounds.left);
            auto* dst = reinterpret_cast<std::uint8_t*>(&result[y * width + x]);
            for (int c = 0; c < 3; ++c)
                dst[c] = std::uint8_t(std::min(255, src[c] + (dst[c] * (255 - src[3]) + 127) / 255));
        }
    }
    gpu.context->Unmap(staging.get(), 0);
    return result;
}

void savePreview(Image& frame, bool desktop = false)
{
    BITMAPINFO info{};
    auto& header = info.bmiHeader;
    header.biSize = sizeof(header);
    header.biWidth = width;
    header.biHeight = -height;
    header.biPlanes = 1;
    header.biBitCount = 32;
    header.biCompression = BI_RGB;
    header.biSizeImage = width * height * 4;
    HDC dc = CreateCompatibleDC(nullptr);
    winrt::check_bool(dc);
    void* pixels = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    winrt::check_bool(bitmap);
    const auto old = SelectObject(dc, bitmap);
    std::memcpy(pixels, frame.data(), header.biSizeImage);
    if (desktop) {
        // Add the paused GDI panel to the comparison sheet, without any live window.
        auto region = CreateRoundRectRgn(300, 432, 741, 613, 76, 76);
        SelectClipRgn(dc, region);
        DeleteObject(region);
        SetViewportOrgEx(dc, 300, 432, nullptr);
        paintDesktopSolid(dc, 440, 180, 1.f, 38, L"纯色 · 已停止采集", true);
    } else {
        paintChrome(dc, width, height, 1.0f, false);
        for (int i = 0; i < buttonCount; ++i)
            paintButton(dc, buttonRect(i, width, height, 1.0f), i, 0, 1.0f, false, false);
    }
    GdiFlush();
    std::memcpy(frame.data(), pixels, header.biSizeImage);
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    for (auto& pixel : frame) pixel |= 0xff000000u;

    BITMAPFILEHEADER file{};
    file.bfType = 0x4d42;
    file.bfOffBits = sizeof(file) + sizeof(header);
    file.bfSize = file.bfOffBits + header.biSizeImage;
    std::ofstream output(desktop ? "desktop-preview.bmp" : "preview.bmp", std::ios::binary);
    output.exceptions(std::ios::failbit | std::ios::badbit);
    output.write(reinterpret_cast<const char*>(&file), sizeof(file));
    output.write(reinterpret_cast<const char*>(&header), sizeof(header));
    output.write(reinterpret_cast<const char*>(frame.data()), header.biSizeImage);
    output.close();
}

int difference(std::uint32_t a, std::uint32_t b)
{
    int sum = 0;
    for (int shift = 0; shift < 24; shift += 8)
        sum += std::abs(int((a >> shift) & 255) - int((b >> shift) & 255));
    return sum;
}

void run()
{
    Geometry g;
    g.layout(width, height, 1.0f);
    const auto background = makeBackdrop(width, height, 1.0f);
    require(background.size() == width * height, "invalid synthetic backdrop");
    Lens lens(nullptr, nullptr);
    lens.setBackdrop(background, width, height);
    auto first = draw(lens, g, background);
    const RECT original = g.panel;
    constexpr int dx = 50;
    g.drag(original, HTCAPTION, dx, 0);
    const auto moved = draw(lens, g, background);
    require(first != moved && first != background, "no visible lens movement");

    // Interior pixels overlapping both positions should follow the fixed grid,
    // not slide with the panel. Avoid the rim, grip and central artwork.
    int fixedError = 0, slidingError = 0;
    for (int y = 50; y < 180; ++y) {
        for (int x = 50; x < 94; ++x) {
            const int i = (g.panel.top + y) * width + g.panel.left + x;
            fixedError += difference(moved[i], first[i]);
            slidingError += difference(moved[i], first[i - dx]);
        }
    }
    std::printf("Backdrop RGB error: stationary=%d sliding=%d\n", fixedError, slidingError);
    require(fixedError < slidingError, "sampled backdrop stuck to lens");

    const auto before = g.panel;
    g.zoom({(before.left + before.right) / 2, (before.top + before.bottom) / 2}, 1.25f);
    const auto enlarged = draw(lens, g, background);
    require(g.panel.right - g.panel.left > before.right - before.left && enlarged != moved,
            "lens did not resize");
    savePreview(first);
    // Render two independent panel states on an entirely synthetic monitor.
    const D3D11_TEXTURE2D_DESC desc{width, height, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0},
                                   D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE};
    const D3D11_SUBRESOURCE_DATA data{background.data(), width * 4, 0};
    winrt::com_ptr<ID3D11Texture2D> grid;
    winrt::check_hresult(lens.gpu().device->CreateTexture2D(&desc, &data, grid.put()));
    g.panel = {56, 137, 496, 387};
    auto sheet = draw(lens, g, background, grid.get());
    OffsetRect(&g.panel, 488, 0);
    sheet = draw(lens, g, sheet, grid.get(), Material::Frost);
    savePreview(sheet, true);
    std::puts("Demo WARP: drag, zoom and composed 1040x650 preview passed");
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
        std::fprintf(stderr, "Demo WARP HRESULT 0x%08X\n", static_cast<unsigned>(e.code()));
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Demo WARP: %s\n", e.what());
    }
    return EXIT_FAILURE;
}
