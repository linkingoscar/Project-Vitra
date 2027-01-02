// WARP only. The frame pool and all updates are generated in memory.
#include "last_frame.h"
#include "capture_area.h"
#include "lens.h"
#include "layout.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
using namespace vitra;
using Image = std::vector<uint32_t>;

void require(bool ok, const char* reason)
{
    if (!ok) throw std::runtime_error(reason);
}

uint64_t pixels(RECT r)
{
    return uint64_t(r.right - r.left) * (r.bottom - r.top);
}

Image readPixels(const atrium::Gpu& gpu, ID3D11Texture2D* source)
{
    D3D11_TEXTURE2D_DESC d{};
    source->GetDesc(&d);
    require(d.Format == DXGI_FORMAT_B8G8R8A8_UNORM && d.MipLevels == 1, "unexpected pixel format");
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = d.MiscFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    winrt::com_ptr<ID3D11Texture2D> read;
    winrt::check_hresult(gpu.device->CreateTexture2D(&d, nullptr, read.put()));
    gpu.context->CopyResource(read.get(), source);
    Image result(size_t(d.Width) * d.Height);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    winrt::check_hresult(gpu.context->Map(read.get(), 0, D3D11_MAP_READ, 0, &mapped));
    for (UINT y = 0; y < d.Height; ++y)
        std::memcpy(result.data() + y * d.Width, static_cast<const BYTE*>(mapped.pData) + y * mapped.RowPitch,
                    d.Width * sizeof(uint32_t));
    gpu.context->Unmap(read.get(), 0);
    return result;
}

Image draw(Lens& lens, const Geometry& g, Material material, const LastFrame& cache)
{
    require(lens.drawDesktop(g, material, cache.get(), {}, cache.origin()), "offscreen draw failed");
    return readPixels(lens.gpu(), lens.offscreen());
}

Geometry page(RECT work, float dpi, int apps, VgDockStyle style = VG_DOCK_STYLE_DEFAULT)
{
    const auto layout = dock::layout::place(work, dpi, apps, 0, dock::DockMetrics{style});
    Geometry g;
    g.dock = true;
    g.dockEdge = style.edge;
    g.area = work;
    g.panel = layout.panel;
    g.radiusDip = 27;
    g.scale = layout.dpi;
    g.workScale = dpi;
    return g;
}

struct Stats {
    uint64_t cacheBytes, savedBytes, copiedPixels, savedPixels;
};

Stats exercise(Lens& lens, SIZE size, float dpi, LONG taskbar)
{
    const auto& gpu = lens.gpu();
    const RECT screen{0, 0, size.cx, size.cy};
    const RECT work{0, 0, size.cx, size.cy - taskbar};
    const auto narrow = page(work, dpi, 3), wide = page(work, dpi, 20);
    const auto area = captureArea(narrow, size), expanded = captureArea(wide, size);
    const auto strip = area.storage;
    require(strip.left == 0 && strip.right == size.cx && strip.top > 0 && strip.bottom == size.cy &&
            strip.top % 64 == 0 && area.view.left % 64 == 0 && area.view.right % 64 == 0 &&
            EqualRect(&strip, &expanded.storage), "Dock page changed the aligned strip");
    RECT padded = surfaceBounds(narrow), required{}, covered{};
    constexpr int pad = atrium::GlassRenderer::kPad;
    InflateRect(&padded, pad, pad);
    require(IntersectRect(&required, &padded, &screen) && IntersectRect(&covered, &area.view, &required) &&
            EqualRect(&required, &covered), "damage filter clipped the glass sampling margin");
    Geometry floating;
    floating.layoutArea(work, dpi);
    const auto movable = captureArea(floating, size);
    require(EqualRect(&movable.storage, &screen), "freely movable panel lost source pixels");

    const D3D11_TEXTURE2D_DESC desc{UINT(size.cx), UINT(size.cy), 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM,
                                   {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE};
    winrt::com_ptr<ID3D11Texture2D> pool;
    // Neither the stripes nor the gradient repeats at the 64-pixel mip grid.
    const auto colorAt = [](LONG x, LONG y) {
        const auto stripe = (x / 13 + y / 7) % 2 != 0 ? 0xf000u : 0x1000u;
        return 0xff000000u | (((3 * x + 11 * y) & 255) << 16) | stripe | ((7 * y + x) & 255);
    };
    {
        Image pattern(size_t(size.cx) * size.cy);
        for (LONG y = 0; y < size.cy; ++y)
            for (LONG x = 0; x < size.cx; ++x)
                pattern[y * size.cx + x] = colorAt(x, y);
        const D3D11_SUBRESOURCE_DATA data{pattern.data(), UINT(size.cx) * 4, 0};
        winrt::check_hresult(gpu.device->CreateTexture2D(&desc, &data, pool.put()));
    }

    LastFrame full, cache;
    const VgCopyPlan outside{1, 0, {}};
    const auto reference = full.copy(gpu, pool.get());
    const auto seed = cache.copy(gpu, pool.get(), strip, outside);
    {
        // One narrow allocation per edge. A switch must never reuse pixels
        // from the previous strip, even with an empty dirty-region plan.
        LastFrame selected;
        for (unsigned edge : {0u, 1u, 2u, 3u, 0u}) {
            VgDockStyle style = VG_DOCK_STYLE_DEFAULT;
            style.edge = edge;
            const auto initial = page(work, dpi, 3, style);
            const auto region = captureArea(initial, size);
            const auto bounds = region.storage;
            require(!selected.covers(region.view), "edge change did not exercise a new seed");
            const auto update = selected.copy(gpu, pool.get(), bounds, outside);
            require(update.redraw && update.pixels == pixels(bounds) && update.pixels < reference.pixels &&
                    selected.covers(region.view) && !(bounds.left % 64 || bounds.top % 64) &&
                    (edge < 2 ? bounds.right - bounds.left == size.cx : bounds.bottom - bounds.top == size.cy),
                    "switch failed to seed the newly selected aligned strip");
            require(draw(lens, initial, Material::Clear, selected) == draw(lens, initial, Material::Clear, full),
                    "clear edge differs from the uncropped static desktop");
            for (unsigned align : {1u, 2u}) {
                style.alignment = align;
                style.icon_dip = 64;
                style.margin = 48;
                style.spacing = 28;
                const auto changed = page(work, dpi, 4, style);
                const auto preview = captureArea(changed, size);
                require(EqualRect(&preview.storage, &bounds) && selected.covers(preview.view) &&
                        draw(lens, changed, Material::Frost, selected) == draw(lens, changed, Material::Frost, full),
                        "edge preview differs from uncropped static desktop");
            }
        }
        std::puts("Static edges: bottom/top/left/right/bottom matched full source pixels for clear and frost");
    }
    // No second source frame: slide to either extreme, grow and shrink the row.
    for (VgDockStyle style : {VgDockStyle{1, 64, 28, 48, 100, 0}, VgDockStyle{2, 32, 8, 4, 0, 0}}) {
        auto changed = page(work, dpi, 6, style);
        const auto region = captureArea(changed, size);
        require(EqualRect(&strip, &region.storage) && cache.covers(region.view) &&
                draw(lens, changed, Material::Clear, cache) == draw(lens, changed, Material::Clear, full),
                "Dock settings preview escaped the cropped cache on a static desktop");
    }
    std::puts("Dock settings: static frame covers extreme icon sizes, gaps and alignments");
    require(reference.pixels == pixels(screen) && seed.pixels == pixels(strip) && seed.redraw &&
            cache.get() && cache.get() != pool.get() && cache.origin().x == 0 && cache.origin().y == strip.top &&
            cache.covers(expanded.view) && !cache.covers(screen), "incomplete initial snapshot");
    winrt::com_ptr<ID3D11Texture2D> allocation;
    allocation.copy_from(cache.get());
    D3D11_TEXTURE2D_DESC stored{};
    allocation->GetDesc(&stored);
    require(stored.Width == UINT(size.cx) && stored.Height == UINT(strip.bottom - strip.top),
            "cache did not allocate the actual strip");
    for (auto material : {Material::Clear, Material::Frost})
        require(draw(lens, narrow, material, full) == draw(lens, narrow, material, cache),
                "cropped glass differs from full-frame rendering");

    const auto oldPage = draw(lens, wide, Material::Clear, full);
    const LONG y = (narrow.panel.top + narrow.panel.bottom) / 2;
    const RECT side{wide.panel.left + 80, y - 12, wide.panel.left + 128, y + 12};
    const RECT center{size.cx / 2 - 24, y - 12, size.cx / 2 + 24, y + 12};
    require(side.right <= area.view.left && side.left > expanded.view.left, "invalid hidden test patch");
    const auto patch = [&](RECT r, uint32_t color) {
        const D3D11_BOX box{UINT(r.left), UINT(r.top), 0, UINT(r.right), UINT(r.bottom), 1};
        const Image block(size_t(pixels(r)), color);
        gpu.context->UpdateSubresource(pool.get(), 0, &box, block.data(), UINT(r.right - r.left) * 4, 0);
        OffsetRect(&r, -strip.left, -strip.top);
        return asArea(r);
    };
    VgCopyPlan plan{1, 0, {}};
    plan.local.count = 1;
    plan.local.areas[0] = patch(side, 0xff02fe17);
    // Reusing the borrowed buffer must not change a snapshot on a cache miss.
    const auto idle = cache.copy(gpu, pool.get(), strip, outside);
    require(!idle.pixels && !idle.redraw && draw(lens, wide, Material::Clear, cache) == oldPage,
            "unrelated damage touched cached pixels");
    const auto hidden = cache.copy(gpu, pool.get(), strip, plan);
    require(hidden.pixels == pixels(side) && !hidden.redraw, "off-page update triggered a redraw");
    full.copy(gpu, pool.get());
    // No new frame arrives when the user switches to a wider page.
    const auto nextPage = draw(lens, wide, Material::Clear, cache);
    require(nextPage != oldPage && nextPage == draw(lens, wide, Material::Clear, full),
            "static expansion exposed stale pixels");

    const auto before = draw(lens, narrow, Material::Clear, cache);
    plan.redraw = 1;
    plan.local.count = 2;
    plan.local.areas[0] = patch(center, 0xffef0df1);
    plan.local.areas[0].width /= 2;
    plan.local.areas[1] = plan.local.areas[0];
    plan.local.areas[1].x += plan.local.areas[0].width;
    full.copy(gpu, pool.get());
    // A sentinel outside the requested box exposes accidental full copies.
    patch(side, 0xff1040ff);
    const auto visible = cache.copy(gpu, pool.get(), strip, plan);
    const auto after = draw(lens, narrow, Material::Clear, cache);
    require(visible.pixels == pixels(center) && visible.redraw && after != before &&
            after == draw(lens, narrow, Material::Clear, full), "local damage missed a visible patch");
    require(draw(lens, wide, Material::Clear, cache) == draw(lens, wide, Material::Clear, full),
            "incremental copy changed pixels outside the requested box");

    // A bad tail invalidates the complete plan, even after a valid first box.
    plan.redraw = 0;
    plan.local.areas[1] = {std::numeric_limits<int32_t>::max(), 0, 8, 8};
    const auto fallback = [&](const VgCopyPlan& malformed) {
        const auto copied = cache.copy(gpu, pool.get(), strip, malformed);
        require(copied.pixels == seed.pixels && copied.redraw && cache.get() == allocation.get(),
                "bad metadata did not refresh the existing allocation");
    };
    fallback(plan);
    full.copy(gpu, pool.get());
    require(draw(lens, wide, Material::Clear, cache) == draw(lens, wide, Material::Clear, full),
            "invalid plan lost a change outside its valid prefix");
    plan.local.count = VG_DAMAGE_LIMIT + 1;
    fallback(plan);
    fallback({});

    auto shifted = strip;
    OffsetRect(&shifted, 0, -64);
    const auto moved = cache.copy(gpu, pool.get(), shifted, outside);
    require(moved.redraw && moved.pixels == seed.pixels && cache.origin().y == shifted.top &&
            cache.get() == allocation.get() && readPixels(gpu, cache.get()).front() == colorAt(0, shifted.top),
            "same-sized origin change failed to reseed in place");
    shifted.bottom = strip.bottom;
    const auto resized = cache.copy(gpu, pool.get(), shifted, outside);
    require(resized.redraw && resized.pixels == pixels(shifted) && cache.covers(strip) &&
            draw(lens, narrow, Material::Frost, cache) == draw(lens, narrow, Material::Frost, full),
            "resized snapshot was not fully refreshed");

    // Four source events: initial frame, miss, off-page patch and visible patch.
    const auto copied = seed.pixels + idle.pixels + hidden.pixels + visible.pixels;
    const auto bytes = uint64_t(stored.Width) * stored.Height * sizeof(uint32_t);
    return {bytes, reference.pixels * sizeof(uint32_t) - bytes, copied, 4 * reference.pixels - copied};
}
} // namespace

int main()
{
    try {
        winrt::init_apartment();
        {
            Lens lens(nullptr, nullptr);
            const auto hd = exercise(lens, {1920, 1080}, 1.25f, 60);
            const auto uhd = exercise(lens, {3840, 2160}, 2.f, 0);
            std::printf("Desktop damage: 1080p cache_bytes=%llu saved_bytes=%llu copied_px=%llu saved_px=%llu"
                        " | 4K cache_bytes=%llu saved_bytes=%llu copied_px=%llu saved_px=%llu\n",
                        hd.cacheBytes, hd.savedBytes, hd.copiedPixels, hd.savedPixels,
                        uhd.cacheBytes, uhd.savedBytes, uhd.copiedPixels, uhd.savedPixels);
        }
        winrt::uninit_apartment();
        return 0;
    } catch (const winrt::hresult_error& e) {
        std::fprintf(stderr, "Desktop damage HRESULT 0x%08X\n", static_cast<unsigned>(e.code()));
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Desktop damage failed: %s\n", e.what());
    }
    return 1;
}
