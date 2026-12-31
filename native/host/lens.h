#pragma once

#include "geometry.h"
#include "render/glass_renderer.h"
#include "vitra_glass.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace vitra {

enum class Material { Clear, Frost, Solid };
RECT surfaceBounds(const Geometry& geometry);
atrium::GlassParams mapMaterial(const Geometry& geometry, Material material, const VgCmd& params);

// Owned by the MTA render thread. A null HWND selects the offscreen test path.
class Lens {
public:
    Lens(HWND target, HMONITOR monitor);
    void setBackdrop(const std::vector<std::uint32_t>& pixels, int w, int h);
    bool draw(const Geometry& geometry, Material material);
    // Desktop geometry is in monitor-relative pixels. The HWND tracks surfaceBounds.
    bool drawDesktop(const Geometry& geometry, Material material, ID3D11Texture2D* frame,
                     const VgCmd& params = {}, POINT origin = {});
    const atrium::Gpu& gpu() const { return device; }
    ID3D11Texture2D* offscreen() const { return renderer->OffscreenTarget(); }

private:
    bool render(const Geometry& geometry, Material material, ID3D11Texture2D* source,
                bool desktop, const VgCmd& params, POINT origin = {});
    bool dockPipeline{};
    HWND target;
    atrium::Gpu device;
    winrt::com_ptr<ID3D11Texture2D> background;
    std::unique_ptr<atrium::GlassRenderer> renderer;
};

} // namespace vitra
