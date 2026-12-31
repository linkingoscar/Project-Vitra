// A 160 Hz input trace, not a claim about the CI runner's display. Measure
// completion on WARP after the synthetic source is ready. No WGC or HWNDs.
#include "art.h"
#include "capture_area.h"
#include "last_frame.h"
#include "layout.h"
#include "dock_4k_scene.h"

#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <numeric>
#include <stdexcept>

namespace {
using namespace vitra;
using namespace vitra::dock;
using namespace synthetic4k;
using Pixels = synthetic4k::Image;
using Clock = std::chrono::steady_clock;
constexpr int hz = 160, warmup = 8;
constexpr double budget = 1000. / hz;
constexpr RECT desktopRect{0, 0, width, height};
int w(RECT r) { return r.right - r.left; }
int h(RECT r) { return r.bottom - r.top; }
uint64_t area(RECT r) { return uint64_t(w(r)) * h(r); }

void require(bool ok, const char* what)
{
    if (!ok) throw std::runtime_error(what);
}

// Use separate textures to model the producer and a borrowed, mutable frame.
// No upload, animation generation or readback is charged to the Dock.
struct Source {
    const atrium::Gpu& gpu;
    winrt::com_ptr<ID3D11Texture2D> still, frame;
    winrt::com_ptr<ID3D11Query> complete;
    winrt::com_ptr<ID3D11DeviceContext3> async;
    winrt::handle ready;

    Source(const atrium::Gpu& device, const Pixels& image) : gpu(device)
    {
        const D3D11_TEXTURE2D_DESC desc{width, height, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM,
                                        {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE};
        const D3D11_SUBRESOURCE_DATA data{image.data(), width * 4, 0};
        winrt::check_hresult(gpu.device->CreateTexture2D(&desc, &data, still.put()));
        winrt::check_hresult(gpu.device->CreateTexture2D(&desc, nullptr, frame.put()));
        const D3D11_QUERY_DESC query{D3D11_QUERY_EVENT};
        winrt::check_hresult(gpu.device->CreateQuery(&query, complete.put()));
        async = gpu.context.try_as<ID3D11DeviceContext3>();
        if (async) {
            ready = winrt::handle(CreateEventW(nullptr, FALSE, FALSE, nullptr));
            if (!ready) winrt::throw_last_error();
        }
    }

    // One outstanding marker. Submit before painting the CPU icon layer so
    // WARP can begin rendering immediately. No work spills into another frame.
    void submit() const
    {
        gpu.context->End(complete.get());
        if (async) async->Flush1(D3D11_CONTEXT_TYPE_ALL, ready.get());
        else gpu.context->Flush();
    }

    void wait() const
    {
        // Sleep until the completion event, not a system clock tick. A busy
        // polling thread competes for the same virtual CPUs as WARP. Verify
        // the query on both paths. MSVC steady_clock uses QPC.
        const auto limit = Clock::now() + std::chrono::seconds(5);
        if (async) {
            const auto result = WaitForSingleObject(ready.get(), 5000);
            if (result == WAIT_FAILED) winrt::throw_last_error();
            require(result == WAIT_OBJECT_0, "WARP event timeout");
        }
        unsigned polls{};
        for (;;) {
            const auto hr = gpu.context->GetData(complete.get(), nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH);
            winrt::check_hresult(hr);
            if (hr == S_OK) return;
            require(Clock::now() < limit, "WARP completion timeout");
            if (++polls < 16 || !SwitchToThread()) YieldProcessor();
        }
    }

    void scroll(RECT r, int shift, bool vertical) const
    {
        const auto move = [&](int dx, int dy, int sx, int sy, int cw, int ch) {
            if (!cw || !ch) return;
            const D3D11_BOX box{UINT(r.left + sx), UINT(r.top + sy), 0,
                                UINT(r.left + sx + cw), UINT(r.top + sy + ch), 1};
            gpu.context->CopySubresourceRegion(frame.get(), 0, r.left + dx, r.top + dy, 0, still.get(), 0, &box);
        };
        if (vertical) {
            move(0, 0, 0, shift, w(r), h(r)-shift);
            move(0, h(r)-shift, 0, 0, w(r), shift);
        } else {
            move(0, 0, shift, 0, w(r)-shift, h(r));
            move(w(r)-shift, 0, 0, 0, shift, h(r));
        }
    }
};

Pixels readback(const Lens& lens)
{
    const auto& gpu = lens.gpu();
    D3D11_TEXTURE2D_DESC d{};
    lens.offscreen()->GetDesc(&d);
    d.BindFlags = d.MiscFlags = 0;
    d.Usage = D3D11_USAGE_STAGING;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    winrt::com_ptr<ID3D11Texture2D> stage;
    winrt::check_hresult(gpu.device->CreateTexture2D(&d, nullptr, stage.put()));
    gpu.context->CopyResource(stage.get(), lens.offscreen());
    Pixels pixels(size_t(d.Width) * d.Height);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    winrt::check_hresult(gpu.context->Map(stage.get(), 0, D3D11_MAP_READ, 0, &mapped));
    for (UINT y = 0; y < d.Height; ++y)
        std::memcpy(pixels.data() + size_t(y)*d.Width,
                    static_cast<const BYTE*>(mapped.pData) + y*mapped.RowPitch, d.Width * 4);
    gpu.context->Unmap(stage.get(), 0);
    return pixels;
}

void over(Pixels& background, RECT r, const Pixels& image)
{
    require(image.size() == area(r) && r.left >= 0 && r.top >= 0 && r.right <= width &&
            r.bottom <= height, "preview layer outside canvas");
    for (int y = 0; y < h(r); ++y) {
        const auto* src = reinterpret_cast<const BYTE*>(image.data() + y*w(r));
        auto* dst = reinterpret_cast<BYTE*>(background.data() + (y+r.top)*width + r.left);
        for (int x = 0; x < w(r); ++x, src += 4, dst += 4)
            for (int c = 0; c < 3; ++c)
                dst[c] = BYTE(std::min(255, src[c] + (dst[c]*(255-src[3]) + 127)/255));
    }
}

void save(const Pixels& pixels)
{
    const BITMAPINFOHEADER info{sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB, width*height*4};
    BITMAPFILEHEADER file{};
    file.bfType = 0x4d42;
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = file.bfOffBits + info.biSizeImage;
    std::ofstream output("dock-4k-preview.bmp", std::ios::binary);
    output.exceptions(std::ios::failbit | std::ios::badbit);
    output.write(reinterpret_cast<const char*>(&file), sizeof(file));
    output.write(reinterpret_cast<const char*>(&info), sizeof(info));
    output.write(reinterpret_cast<const char*>(pixels.data()), info.biSizeImage);
    output.close();
}

struct Times {
    std::array<double, hz> ms{};
    double percentile(int percent) const
    {
        auto sorted = ms;
        std::sort(sorted.begin(), sorted.end());
        return sorted[(hz*percent+99)/100-1];
    }
    double rate() const { return hz*1000. / std::accumulate(ms.begin(), ms.end(), 0.); }
    double overBudget() const
    {
        return 100. * std::count_if(ms.begin(), ms.end(), [](double t) { return t > budget; }) / hz;
    }
};

enum class Mode { FullControl, Strip, Local, Outside };
using Samples = std::array<Pixels, 3>;

Samples exercise(Lens& lens, const Source& source, const Pixels& desktopImage, Mode mode, const char* name)
{
    Samples samples;
    Art art;
    art.live = true;
    art.tiles = {{1,L"Files",3},{2,L"Browser",2},{3,L"Notes",1},{4,L"Calculator"},
                 {5,L"Paint",1,true},{6,L"Settings"},{7,L"Terminal",2},{8,L"Monitor",1}};
    const auto& gpu = lens.gpu();
    Geometry g;
    g.area = {0,0,width,height-taskbar};
    g.dock = true;
    g.workScale = g.scale = dpi;
    g.radiusDip = 27;
    const auto count = int(art.tiles.size());
    g.panel = layout::place(g.area, dpi, count, 0, art.metrics).panel;
    const auto bounds = captureArea(g, {width, height});
    const auto storage = mode == Mode::FullControl ? desktopRect : bounds.storage;
    const auto overlay = layout::overlayRect(g.panel, dpi, art.metrics);
    const VgCmd params{sizeof(VgCmd), VG_SYNC, 1, 1, VG_ALLOW, VG_CLEAR,
                       .895f, .045f, 19.f, .84f, .17f, 27.f, 21.f, .5f, theme::glassTint(0xadd6ff)};
    // As in desktop.damage, supply the pre-clipped MacDock plan directly.
    // The C++ harness measures consumption, not Rust policy or WGC latency.
    require(document.bottom <= bounds.storage.top && video.bottom <= bounds.storage.top &&
            silk.left >= bounds.view.left && silk.right <= bounds.view.right &&
            silk.top >= bounds.view.top && silk.bottom <= bounds.view.bottom, "fixture escaped capture geometry");
    VgCopyPlan plan{};
    if (mode == Mode::Local || mode == Mode::Outside) plan.valid = 1;
    if (mode == Mode::Local) {
        auto dirty = silk;
        OffsetRect(&dirty, -storage.left, -storage.top);
        plan.local.areas[0] = asArea(dirty);
        plan.local.count = plan.redraw = 1;
    }
    gpu.context->CopyResource(source.frame.get(), source.still.get());
    LastFrame cache;
    cache.copy(gpu, source.frame.get(), storage);
    const auto render = [&] {
        require(lens.drawDesktop(g, Material::Clear, cache.get(), params, cache.origin()), "offscreen draw failed");
    };
    render();
    source.submit();
    source.wait();
    const auto original = readback(lens);
    const auto allocation = cache.get();
    Pixels layer(area(overlay));
    Times total, icons, producer, generation, submission, wait;
    uint64_t copied{}, painted{};
    unsigned redraws{}, paints{};
    for (int i = -warmup; i < hz; ++i) {
        const auto started = Clock::now();
        const int frame = (i+hz)%hz;
        source.scroll(document, frame*3, true);
        source.scroll(video, frame*2, false);
        if (mode != Mode::Outside) source.scroll(silk, frame*2, false);
        source.submit();
        source.wait();
        const auto ready = Clock::now();
        const auto update = cache.copy(gpu, source.frame.get(), storage, plan);
        if (update.redraw) render();
        const bool submitted = update.pixels || update.redraw;
        if (submitted) source.submit();
        const auto animate = Clock::now();
        const double x = layout::centerX(0, count, w(g.panel), dpi, art.metrics) +
            (.5 + .49 * std::sin(i*6.283185307179586/hz)) * (count-1) * art.metrics.pitch()*dpi;
        art.hovered = layout::hit({std::lround(x), h(g.panel)/2}, art, dpi);
        layout::advance(art, dpi, x, budget, false, i == -warmup);
        const RECT dirty = repaintArt(layer.data(), w(overlay), h(overlay), dpi, art, i == -warmup);
        const auto paintedAt = Clock::now();
        if (submitted) source.wait();
        const auto done = Clock::now();
        if (i < 0) continue;
        using Ms = std::chrono::duration<double, std::milli>;
        total.ms[i] = Ms(done-ready).count();
        icons.ms[i] = Ms(paintedAt-animate).count();
        producer.ms[i] = Ms(done-started).count();
        generation.ms[i] = Ms(ready-started).count();
        submission.ms[i] = Ms(animate-ready).count();
        wait.ms[i] = submitted ? Ms(done-paintedAt).count() : 0.;
        copied += update.pixels;
        redraws += update.redraw;
        if (!IsRectEmpty(&dirty)) {
            painted += area(dirty);
            ++paints;
        }
        if (i == 0 || i == hz / 2 || i == hz - 1) {
            auto& glass = samples[i == 0 ? 0 : i == hz / 2 ? 1 : 2];
            glass = readback(lens);
            require((glass == original) == (i == 0 || mode == Mode::Outside), "unexpected glass at checkpoint");
        }
        if (!i && mode == Mode::Local) {
            // Frame zero is the unshifted desktop. Preview generation is
            // outside the measured interval and consumes no user's pixels.
            Pixels preview(desktopImage);
            over(preview, surfaceBounds(g), samples.front());
            over(preview, overlay, layer);
            save(preview);
        }
    }
    const uint64_t expected = mode == Mode::Local ? area(silk) : mode == Mode::Outside ? 0 : area(storage);
    require(cache.get() == allocation && copied == expected*hz && paints > hz/2 &&
            redraws == (mode == Mode::Outside ? 0u : unsigned(hz)),
            "damage, animation, or cache reuse invariant failed");
    std::printf("Dock 4K %s frames=%d glass=%u paints=%u copy_bytes/frame=%llu cache_bytes=%llu "
                "overlay_redraw_pct=%.2f icon_p95_ms=%.3f p50_ms=%.3f p95_ms=%.3f p99_ms=%.3f "
                "over_6.25ms_pct=%.2f dock_completed_per_s=%.2f with_source_per_s=%.2f "
                "source_p50_ms=%.3f submit_p50_ms=%.3f wait_p50_ms=%.3f wait_p95_ms=%.3f "
                "source_p95_ms=%.3f submit_p95_ms=%.3f with_source_p95_ms=%.3f with_source_over_pct=%.2f\n",
                name, hz, redraws, paints, copied*4/hz, area(storage)*4, 100.*painted/(area(overlay)*hz),
                icons.percentile(95), total.percentile(50), total.percentile(95), total.percentile(99),
                total.overBudget(), total.rate(), producer.rate(), generation.percentile(50),
                submission.percentile(50), wait.percentile(50), wait.percentile(95),
                generation.percentile(95), submission.percentile(95), producer.percentile(95), producer.overBudget());
    return samples;
}

// Deliberately outside the timing trace. Compare each transition with a
// fresh, full-screen snapshot of exactly the same mutable producer frame.
void invalidation(Lens& lens, const Source& source)
{
    const auto& gpu = lens.gpu();
    gpu.context->CopyResource(source.frame.get(), source.still.get());
    Geometry g;
    g.area = {0, 0, width, height - taskbar};
    g.dock = true;
    g.workScale = g.scale = dpi;
    DockMetrics metrics;
    g.panel = layout::place(g.area, dpi, 8, 0, metrics).panel;
    LastFrame cache;
    VgCopyPlan skip{};
    skip.valid = 1;
    const auto compare = [&](Material material) {
        const auto draw = [&](const LastFrame& frame) {
            require(frame.covers(captureArea(g, {width, height}).view), "filter guard outside snapshot");
            require(lens.drawDesktop(g, material, frame.get(), {}, frame.origin()), "transition draw failed");
            source.submit();
            source.wait();
            return readback(lens);
        };
        LastFrame full;
        full.copy(gpu, source.frame.get());
        const auto actual = draw(cache);
        require(actual == draw(full), "transition diverged from full-screen pixels");
        return actual;
    };
    const auto bottom = captureArea(g, {width, height}).storage;
    cache.copy(gpu, source.frame.get(), bottom);
    const auto clear = compare(Material::Clear);
    require(video.bottom <= bottom.top, "video intersects bottom strip");
    source.scroll(video, 213, false);
    const auto outside = cache.copy(gpu, source.frame.get(), bottom, skip);
    require(!outside.redraw && !outside.pixels && compare(Material::Frost) != clear,
            "material change lost after outside damage");
    g.panel = layout::place(g.area, dpi, 16, 0, metrics).panel;
    compare(Material::Frost);

    // A changed edge requires a fresh seed even with an empty damage list.
    for (unsigned edge : {1u, 2u, 3u, 0u}) {
        g.dockEdge = metrics.edge = edge;
        g.panel = layout::place(g.area, dpi, 8, 0, metrics).panel;
        const auto storage = captureArea(g, {width, height}).storage;
        const auto update = cache.copy(gpu, source.frame.get(), storage, skip);
        require(update.redraw && update.pixels == area(storage), "old strip reused across edges");
        compare(Material::Clear);
    }
    source.scroll(silk, 117, false);
    auto bad = skip;
    bad.local.count = 1;
    bad.local.areas[0] = {-1, 0, 10, 10};
    require(cache.copy(gpu, source.frame.get(), bottom, bad).pixels == area(bottom), "invalid damage did not reseed");
    require(compare(Material::Clear) != clear, "invalid damage retained old pixels");

    // A dropped source must release the session-local texture and its origin.
    bool rejected{};
    try { cache.copy(gpu, nullptr, bottom); }
    catch (const std::invalid_argument&) { rejected = true; }
    require(rejected && !cache.get() && !cache.covers(bottom) && !cache.origin().x && !cache.origin().y,
            "lost source retained cache");
    gpu.context->CopyResource(source.frame.get(), source.still.get());
    require(cache.copy(gpu, source.frame.get(), bottom, skip).pixels == area(bottom) &&
            compare(Material::Clear) == clear, "fresh session inherited stale pixels");
    cache.clear();
    require(!cache.get() && !cache.covers(bottom), "retired snapshot still accessible");
    std::puts("Dock 4K full-frame parity: outside video, frost, 8->16 tiles, four edges, bad damage, loss and reseed");
}

void run()
{
    std::puts("Dock 4K 3840x2160 DPI=192 input=160Hz step=6.25ms WARP offscreen without WGC, DWM or vsync");
    const auto scene = desktop();
    Lens lens(nullptr, nullptr);
    const Source source(lens.gpu(), scene);
    std::printf("Dock 4K sync=%s, one completed frame per sample\n",
                source.async ? "Flush1 event + query" : "Flush + query");
    const auto full = exercise(lens, source, scene, Mode::FullControl, "full-control");
    require(full == exercise(lens, source, scene, Mode::Strip, "strip"), "strip mismatch");
    require(full == exercise(lens, source, scene, Mode::Local, "local"), "damage mismatch");
    exercise(lens, source, scene, Mode::Outside, "outside");
    std::puts("Dock 4K glass parity at frames 0/80/159, outside damage bypass passed. Physical presentation unverified.");
    invalidation(lens, source);
}
} // namespace

int main()
{
    Gdiplus::GdiplusStartupInput setup;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token, &setup, nullptr) != Gdiplus::Ok) return 1;
    int status = 1;
    try {
        winrt::init_apartment();
        run();
        winrt::uninit_apartment();
        status = 0;
    } catch (const winrt::hresult_error& e) {
        std::fprintf(stderr, "Dock 4K HRESULT 0x%08X\n", static_cast<unsigned>(e.code()));
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Dock 4K failed: %s\n", e.what());
    }
    Gdiplus::GdiplusShutdown(token);
    return status;
}
