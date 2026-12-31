#include "lens.h"

#include <stdexcept>

namespace vitra {
namespace {

// Keep the controls sharp by drawing them after the optical pass.
void overlay(ID2D1DeviceContext2* dc, const Geometry& g, const RECT& bounds, bool desktop)
{
    const float s = g.scale;
    const float x = (bounds.right - bounds.left) * 0.5f;
    const float y = (bounds.bottom - bounds.top) * 0.5f;
    const float inset = float(g.panel.top - bounds.top);
    dc->SetDpi(96, 96);
    winrt::com_ptr<ID2D1SolidColorBrush> ink;
    winrt::check_hresult(dc->CreateSolidColorBrush(D2D1::ColorF(0xffffff, 0.58f), ink.put()));
    const auto grip = D2D1::RectF(x - 18*s, inset + 13*s, x + 18*s, inset + 16*s);
    if (desktop) {
        const float statusX = inset + 30*s, statusY = inset + 28*s;
        const float pauseX = 2*x - inset - 60*s, closeX = 2*x - inset - 29*s, top = inset + 27*s;
        ink->SetColor(D2D1::ColorF(0x0b1830, 0.65f));
        dc->FillEllipse(D2D1::Ellipse({statusX, statusY}, 7*s, 7*s), ink.get());
        for (float cx : {pauseX, closeX})
            dc->FillEllipse(D2D1::Ellipse({cx, top}, 13*s, 13*s), ink.get());
        ink->SetColor(D2D1::ColorF(0x55f5d9, 1.f));
        dc->FillEllipse(D2D1::Ellipse({statusX, statusY}, 4*s, 4*s), ink.get());

        ink->SetColor(D2D1::ColorF(0xffffff, 0.98f));
        for (float sign : {-1.f, 1.f}) {
            const float bar = pauseX + sign * 2.35f*s;
            dc->DrawLine({bar, top - 5*s}, {bar, top + 5*s}, ink.get(), 2.5f*s);
            dc->DrawLine({closeX - 4.5f*s, top - sign * 4.5f*s},
                         {closeX + 4.5f*s, top + sign * 4.5f*s}, ink.get(), 1.75f*s);
        }

        // A fine outline keeps the grip visible even over white documents.
        ink->SetColor(D2D1::ColorF(0x0b1830, 0.32f));
        dc->DrawRoundedRectangle(D2D1::RoundedRect(grip, 1.5f*s, 1.5f*s), ink.get(), 1.5f*s);
        ink->SetColor(D2D1::ColorF(0xffffff, 0.78f));
    }
    dc->FillRoundedRectangle(D2D1::RoundedRect(grip, 1.5f*s, 1.5f*s), ink.get());
    for (float length : {6.f, 12.f}) {
        const float r = 2*x - inset - 18*s, b = 2*y - inset - 18*s;
        dc->DrawLine({r - length*s, b}, {r, b - length*s}, ink.get(), 1.5f*s);
    }
    if (desktop) return; // Keep the working area clear for text and moving content.

    // Two ribbons form a folded V. A dark underprint keeps it legible on the grid.
    auto stroke = [&](float from, float to, float shift, D2D1_COLOR_F color) {
        ink->SetColor(color);
        dc->DrawLine({x + from*s, y + (shift - 20)*s},
                     {x + to*s, y + (shift + 21)*s}, ink.get(), 13*s);
    };
    for (float shift : {3.f, 0.f}) {
        stroke(-23, -3, shift, shift ? D2D1::ColorF(0x09052b, 0.24f) : D2D1::ColorF(0xb9f6ff, 0.82f));
        stroke(23, 3, shift, shift ? D2D1::ColorF(0x09052b, 0.24f) : D2D1::ColorF(0xffffff, 0.98f));
    }
}

} // namespace

RECT surfaceBounds(const Geometry& geometry)
{
    RECT bounds = geometry.panel;
    const int margin = std::lround(18 * geometry.scale);
    InflateRect(&bounds, margin, margin);
    return bounds;
}

Lens::Lens(HWND window, HMONITOR monitor)
    : target(window), device(window ? atrium::Gpu::ForMonitor(monitor) : atrium::Gpu::ForWarp())
{}

void Lens::setBackdrop(const std::vector<std::uint32_t>& pixels, int w, int h)
{
    if (w <= 0 || h <= 0 || pixels.size() != size_t(w) * h)
        throw std::invalid_argument("invalid grid extent");
    const D3D11_TEXTURE2D_DESC desc{UINT(w), UINT(h), 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM,
                                    {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE};
    const D3D11_SUBRESOURCE_DATA data{pixels.data(), UINT(w) * 4, 0};
    background = nullptr;
    winrt::check_hresult(device.device->CreateTexture2D(&desc, &data, background.put()));
}

bool Lens::draw(const Geometry& g, Material material)
{
    return render(g, material, background.get(), false, {});
}

bool Lens::drawDesktop(const Geometry& g, Material material, ID3D11Texture2D* frame,
                       const VgCmd& params, POINT origin)
{
    return render(g, material, frame, true, params, origin);
}

atrium::GlassParams mapMaterial(const Geometry& g, Material material, const VgCmd& params)
{
    const bool frost = material == Material::Frost;
    atrium::GlassParams p{};
    p.inset = float(g.panel.left - surfaceBounds(g).left);
    p.tintA = 1;
    p.lightX = -0.6f;
    p.lightY = -0.8f;

    // Keep the grid demo and legacy callers pixel-compatible.
    if (!params.size) {
        p.radius = float(g.radius());
        p.edge = 21 * g.scale;
        p.refract = frost ? 0.f : std::min(48.f, 19 * g.scale);
        p.dispersion = frost ? 0.f : 0.17f;
        p.blurMix = frost ? 1.f : 0.18f;
        p.blurLod = frost ? 4.6f : 2.4f;
        p.tintMix = frost ? 0.33f : 0.105f;
        p.tintR = 0.68f;
        p.tintG = 0.84f;
        p.tintB = 1;
        p.highlight = frost ? 0.4f : 0.84f;
        p.shadow = 0.50f;
        return p;
    }
    if (params.size != sizeof(VgCmd)) throw std::invalid_argument("invalid material size");
    for (float value : {params.transparency, params.blur, params.refraction, params.highlight,
                        params.dispersion, params.radius, params.edge, params.shadow}) {
        if (!std::isfinite(value)) throw std::invalid_argument("nonfinite material parameter");
    }
    const auto unit = [](float v) { return std::clamp(v, 0.f, 1.f); };
    p.tintMix = 1.f - unit(params.transparency);
    p.tintR = ((params.tint_rgb >> 16) & 255u) / 255.f;
    p.tintG = ((params.tint_rgb >> 8) & 255u) / 255.f;
    p.tintB = (params.tint_rgb & 255u) / 255.f;
    const float blur = unit(params.blur);
    p.blurMix = std::min(1.f, 4.f * blur);
    p.dockScale = g.dock ? std::max(1.f, g.scale) : 0.f;
    // Compensate for physical pixels per DIP without sampling past the ROI guard.
    p.blurLod = std::min(5.5f, 1.f + 4.5f * blur + (g.dock ? std::log2(p.dockScale) : 0.f));
    p.highlight = unit(params.highlight);
    p.shadow = unit(params.shadow);
    p.radius = float(g.radius(params.radius));
    const float half = 0.5f * std::min(g.panel.right - g.panel.left, g.panel.bottom - g.panel.top);
    p.edge = std::min(half, std::clamp(params.edge, 1.f, 24.f) * g.scale);
    if (!frost) {
        p.dispersion = unit(params.dispersion);
        // Budget the outermost RGB offset and the shader's five-tap blur.
        constexpr float pad = float(atrium::GlassRenderer::kPad) - 1.f;
        float limit = pad;
        if (p.blurMix < 1.f) limit = pad / (1.f + p.dispersion);
        if (p.blurMix > 0.f) limit = std::min(limit, pad - 0.75f * std::exp2(p.blurLod));
        p.refract = std::min(limit, std::clamp(params.refraction, 0.f, 24.f) * g.scale);
    }
    return p;
}

bool Lens::render(const Geometry& g, Material material, ID3D11Texture2D* source,
                  bool desktop, const VgCmd& params, POINT origin)
{
    if (!source || material == Material::Solid)
        throw std::logic_error("no glass source");
    const auto p = mapMaterial(g, material, params);
    const auto bounds = surfaceBounds(g);
    const int w = bounds.right - bounds.left, h = bounds.bottom - bounds.top;
    using Renderer = atrium::GlassRenderer;
    if (!renderer || dockPipeline != g.dock) {
        renderer.reset();
        dockPipeline = g.dock;
        if (target)
            renderer = std::make_unique<Renderer>(device, target, w, h, true, !dockPipeline, true, !dockPipeline);
        else
            renderer = std::make_unique<Renderer>(Renderer::Offscreen{}, device, w, h, !dockPipeline, true, !dockPipeline);
    }
    if (!renderer->Ready())
        return false;
    renderer->Resize(w, h);
    // The demo translates inside a fixed canvas. The desktop HWND already moved.
    renderer->SetOffset(desktop ? POINT{} : POINT{bounds.left, bounds.top});
    if (!desktop) renderer->Poll(); // Never map the desktop luminance grid on the CPU.
    renderer->UpdateBackdrop(source, bounds.left - origin.x, bounds.top - origin.y);
    // The Dock has its own icon HWND. An empty callback would still force
    // the upstream glass cache, full-surface copy and D2D begin/end pair.
    std::function<void(ID2D1DeviceContext2*)> paint;
    if (!dockPipeline) paint = [&](auto* dc) { overlay(dc, g, bounds, desktop); };
    if (!renderer->HasBackdrop() || !renderer->Present(p, paint))
        throw std::runtime_error("glass presentation failed");
    return !renderer->LastPresentBusy();
}

} // namespace vitra
