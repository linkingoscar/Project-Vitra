// I9.1 visual controls. All textures originate here, with a null Lens target
// (WARP). No window capture, production switches, desktop pixels or timing.
#include "desktop_chrome.h"
#include "lens.h"
#include "theme.h"
#include "../../../e15/p/trace.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <objidl.h>
using std::max;
using std::min;
#include <gdiplus.h>

namespace {
using namespace vitra;
using namespace vitra::dock;
using perf::check;
using Image = std::vector<std::uint32_t>;

int width(RECT r) { return r.right - r.left; }
int height(RECT r) { return r.bottom - r.top; }

struct Scene {
    Geometry g;
    int w, h;
    int px(double dip) const { return int(std::lround(dip * g.scale)); }

    Scene(int dpi, bool bar)
    {
        g.workScale = g.scale = dpi / 100.f;
        w = px(600);
        h = px(bar ? 216 : 320);
        g.dock = bar;
        if (bar) {
            g.area = {0, 0, w, h - px(20)};
            g.radiusDip = 27;
            g.panel = layout::place(g.area, g.scale, 6, 0).panel;
        } else {
            g.layoutArea({0, 0, w, h}, g.scale);
        }
    }

    Image input(int frame) const
    {
        // Two moving oblique gratings and light/dark regions. The green
        // fundamental is used for registration, without reproducing HLSL.
        const int period = px(32);
        std::vector<double> wave(period);
        for (int i = 0; i < period; ++i)
            wave[i] = std::cos(6.283185307179586 * i / period);
        Image image(size_t(w) * h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const int level = x < w/2 ? 104 : 149;
                const auto v = std::lround(level + 67 * wave[(x + y + px(2*frame)) % period]
                           + 15 * wave[(2 * (x + h - y + px(frame))) % period]);
                image[y*w + x] = 0xff000000u | (0x010101u * v);
            }
        // Dark and light guards flank a three-bit frame number. Deep
        // rectangles keep the lower edge readable with or without bending.
        for (int i = 0; i < 5; ++i) {
            const auto bit = ((frame << 1) | 16) & (1 << i);
            for (int y = g.panel.bottom - px(21); y < g.panel.bottom; ++y)
                std::fill_n(image.begin() + y*w + g.panel.left + px(208 + 12*i),
                            px(12), bit ? 0xffeeeeeeu : 0xff101010u);
        }
        return image;
    }

    // Same premultiplied source-over as dock.preview, with a distinct
    // result buffer to inspect the final placement of the icon window.
    void over(Image& dst, RECT r, const Image& layer, int dx = 0) const
    {
        check(r.left + dx >= 0 && r.top >= 0 && r.right + dx <= w && r.bottom <= h &&
              size_t(width(r)) * height(r) == layer.size(), "layer bounds");
        for (int y = 0; y < height(r); ++y) {
            auto* out = reinterpret_cast<BYTE*>(&dst[(r.top + y)*w + r.left + dx]);
            auto* src = reinterpret_cast<const BYTE*>(&layer[y*width(r)]);
            for (int x = 0; x < width(r); ++x, out += 4, src += 4) {
                for (int c = 0; c < 3; ++c)
                    out[c] = BYTE(std::min(255, src[c] + (out[c]*(255-src[3])+127)/255));
                out[3] = 255;
            }
        }
    }

    void icons(Image& final, Art& art, int dx) const
    {
        const auto rect = layout::overlayRect(g.panel, g.scale, art.metrics);
        Image layer(size_t(width(rect)) * height(rect));
        paintArt(layer.data(), width(rect), height(rect), g.scale, art);
        over(final, rect, layer, dx);
    }

    void marks(Image& final, int mouseX, int dx) const
    {
        // Isolated calibration layer: static cross, a pixel-font V on a
        // known baseline, and an independent moving pointer above the lens.
        const int x = g.panel.right - px(90) + dx;
        const int y = g.dock ? g.panel.top - px(25) : g.panel.bottom - px(45);
        for (int i = -5; i <= 5; ++i) {
            final[y*w + x+i] = final[(y+i)*w + x] = 0xffff008bu;
            if (i >= 0) {
                final[(y-i)*w + x+17-i] = final[(y-i)*w + x+17+i] = 0xff00fb8fu;
                for (int j = 0; j <= i; ++j)
                    final[(px(7)+i)*w + mouseX+j] = 0xff162549u;
            }
        }
    }

    Image solid(Art art) const
    {
        // Opaque paths use neither Lens nor a source. Reuse the panel
        // painter and the Dock fill/foreground from Desktop::paint.
        const int a = width(g.panel), b = height(g.panel);
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), a, -b, 1, 32, BI_RGB};
        HDC dc = CreateCompatibleDC(nullptr);
        void* bits{};
        const auto bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        check(dc && bitmap && bits, "solid DIB");
        auto old = SelectObject(dc, bitmap);
        if (g.dock) {
            RECT rect{0, 0, a, b};
            SetDCBrushColor(dc, theme::colors().panel);
            FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        } else {
            paintDesktopSolid(dc, a, b, g.scale, g.radius(), L"采集已暂停", false);
        }
        GdiFlush();
        Image panel(size_t(a)*b);
        std::memcpy(panel.data(), bits, panel.size()*4);
        SelectObject(dc, old);
        DeleteObject(bitmap);
        DeleteDC(dc);
        for (auto& pixel : panel) pixel |= 0xff000000u;
        Image frame(size_t(w)*h, 0xff32405bu);
        over(frame, g.panel, panel);
        if (g.dock) {
            art.live = false;
            icons(frame, art, 0);
        }
        return frame;
    }
};

Image read(const atrium::Gpu& gpu, ID3D11Texture2D* target, RECT bounds)
{
    D3D11_TEXTURE2D_DESC d{};
    target->GetDesc(&d);
    check(d.Width == UINT(width(bounds)) && d.Height == UINT(height(bounds)) &&
          d.Format == DXGI_FORMAT_B8G8R8A8_UNORM, "offscreen BGRA dimensions");
    d.BindFlags = d.MiscFlags = 0;
    d.Usage = D3D11_USAGE_STAGING;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    winrt::com_ptr<ID3D11Texture2D> stage;
    winrt::check_hresult(gpu.device->CreateTexture2D(&d, nullptr, stage.put()));
    gpu.context->CopyResource(stage.get(), target);
    Image pixels(size_t(d.Width)*d.Height);
    D3D11_MAPPED_SUBRESOURCE map{};
    winrt::check_hresult(gpu.context->Map(stage.get(), 0, D3D11_MAP_READ, 0, &map));
    for (UINT row = 0; row < d.Height; ++row)
        std::memcpy(pixels.data() + row*d.Width, static_cast<BYTE*>(map.pData) + row*map.RowPitch, d.Width*4);
    gpu.context->Unmap(stage.get(), 0);
    return pixels;
}

void write(std::ostream& out, const Image& frame)
{
    out.write(reinterpret_cast<const char*>(frame.data()), std::streamsize(frame.size()*4));
}

// Keep both foreground paths intact. Panel controls are drawn inside Lens,
// so replay the identical pass without D2D ink to isolate their final pixels
// for the translation injection. This replay never supplies the expected
// optical result. The observer measures against the synthetic input.
void sequence(const Scene& s, std::ostream& out, std::ostream& log)
{
    const auto& g = s.g;
    const RECT bounds = surfaceBounds(g);
    const auto* face = g.dock ? "dock" : "panel";
    Art original = perf::pins();
    original.tiles.resize(6);
    write(out, s.solid(original));

    for (const std::string_view fault : {"normal", "flat", "frozen", "moved"}) {
        Lens lens(nullptr, nullptr);
        const auto& gpu = lens.gpu();
        const D3D11_TEXTURE2D_DESC d{UINT(s.w), UINT(s.h), 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM,
                                    {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE};
        winrt::com_ptr<ID3D11Texture2D> texture;
        winrt::check_hresult(gpu.device->CreateTexture2D(&d, nullptr, texture.put()));
        using Renderer = atrium::GlassRenderer;
        std::unique_ptr<Renderer> blank;
        if (!g.dock)
            blank = std::make_unique<Renderer>(Renderer::Offscreen{}, gpu, width(bounds), height(bounds),
                                               true, true, true);
        auto art = original;
        int submitted{};
        for (int i = 0; i < 8; ++i) {
            const bool inject = i >= 3 && i < 6;
            const int dx = inject && fault == "moved" ? 3 : 0;
            auto input = s.input(i);
            write(out, input);
            if (!(inject && fault == "frozen"))
                gpu.context->UpdateSubresource(texture.get(), 0, nullptr, input.data(), s.w*4, 0);
            VgCmd cmd{sizeof(VgCmd), VG_SYNC, 1, 1, VG_ALLOW, VG_CLEAR,
                      .895f, .045f, 19.f, .84f, .17f, g.radiusDip, 21.f, .5f, theme::glassTint(0xadd6ff)};
            if (inject && fault == "flat") cmd.refraction = 0;
            check(lens.drawDesktop(g, Material::Clear, texture.get(), cmd), "offscreen present");
            ++submitted;
            auto actual = read(gpu, lens.offscreen(), bounds);
            auto plate = input;
            auto final = input;
            const int u = s.px(60 + 37*i);
            if (g.dock) {
                s.over(plate, bounds, actual);
                final = plate;
                art.hovered = layout::hit({u, height(g.panel)/2}, art, g.scale);
                layout::advance(art, g.scale, u, 1000./60, false, i == 0);
                s.icons(final, art, dx);
            } else {
                check(blank->Ready(), "plate not ready");
                blank->UpdateBackdrop(texture.get(), bounds.left, bounds.top);
                check(blank->Present(mapMaterial(g, Material::Clear, cmd), [](auto*){}), "blank pass");
                const auto bare = read(gpu, blank->OffscreenTarget(), bounds);
                s.over(plate, bounds, bare);
                if (dx) {
                    // Move only the changed foreground pixels. The source,
                    // panel geometry and optical pass are unchanged.
                    auto shifted = bare;
                    for (size_t j = 0; j < actual.size(); ++j) {
                        if (actual[j] == bare[j]) continue;
                        check(j % width(bounds) + dx < size_t(width(bounds)), "control outside panel");
                        shifted[j+dx] = actual[j];
                    }
                    actual.swap(shifted);
                }
                s.over(final, bounds, actual);
            }
            s.marks(final, g.panel.left + u, dx);
            write(out, plate);
            write(out, final);
            log << face << ',' << fault << ',' << i << ',' << submitted << ',' << g.panel.left+u
                << ',' << s.w << ',' << s.h << ',' << g.panel.left << ',' << g.panel.top
                << ',' << g.panel.right << ',' << g.panel.bottom << '\n';
        }
    }
}
}

int main(int argc, char** argv)
{
    if (argc != 2) return 2;
    Gdiplus::GdiplusStartupInput setup;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token, &setup, nullptr) != Gdiplus::Ok) return 1;
    int status = 1;
    try {
        winrt::init_apartment();
        theme::select(0);
        const auto dpi = std::stoi(argv[1]);
        check(dpi == 100 || dpi == 125 || dpi == 150 || dpi == 200, "unsupported DPI");
        std::ofstream out("visual.bin", std::ios::binary);
        out.exceptions(std::ios::badbit | std::ios::failbit);
        auto log = perf::csv("visual.csv", "face,group,frame,submit,pointer,w,h,left,top,right,bottom");
        for (const bool bar : {true, false}) sequence(Scene(dpi, bar), out, log);
        log.close();
        out.close();
        status = 0;
    } catch (const winrt::hresult_error& e) {
        std::fprintf(stderr, "visual HRESULT 0x%08X\n", unsigned(e.code()));
    } catch (const std::exception& e) {
        std::fprintf(stderr, "visual: %s\n", e.what());
    }
    Gdiplus::GdiplusShutdown(token);
    return status;
}
