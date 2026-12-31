// Fixed synthetic hover workload. The runner only prints aggregate timings.
#include "art.h"
#include "catalog.h"
#include "icons.h"
#include "layout.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <objidl.h>
#include <utility>

using std::max;
using std::min;
#include <gdiplus.h>

using Clock = std::chrono::steady_clock;
using namespace vitra::dock;
constexpr int frames = 96, apps = 4, scans = 20;
constexpr int width = 425, height = 193;
std::atomic<int> decodes{};

double micros(Clock::time_point start)
{
    return std::chrono::duration<double, std::micro>(Clock::now() - start).count();
}

bool reducedFeedback(Art art, bool systemReduced)
{
    if (!systemReduced) art.metrics.strength = 0;
    constexpr int split = width * (height / 2); // Tooltip above, icons and running marks below.
    const auto render = [&] {
        std::vector<uint32_t> pixels(width * height);
        paintArt(pixels.data(), width, height, 1.25f, art);
        return pixels;
    };
    const auto bodyMatches = [&](const auto& a, const auto& b) {
        return std::equal(a.begin() + split, a.end(), b.begin() + split);
    };
    const auto idle = render();
    for (int i : {0, apps}) {
        art.hovered = i;
        art.focused = -1;
        if (layout::advance(art, 1.25f, {}, 16, systemReduced)) return false;
        const auto hover = render();
        if (hover == idle || !bodyMatches(hover, idle)) return false;
        art.focused = i;
        art.hovered = -1;
        if (layout::advance(art, 1.25f, {}, 16, systemReduced) || !art.motionChanged) return false;
        const auto focus = render();
        if (bodyMatches(hover, focus) || !std::equal(hover.begin(), hover.begin() + split, focus.begin()))
            return false;
        layout::setPressed(art, i, systemReduced);
        if (bodyMatches(render(), focus)) return false;
        layout::setPressed(art, -1, systemReduced);
        if (layout::advance(art, 1.25f, {}, 16, systemReduced) || render() != focus) return false;
    }
    art.focused = -1;
    art.tiles.front().active = true;
    return !bodyMatches(render(), idle);
}

bool partialOverlay(const Tile& decoded)
{
    constexpr int count = 16;
    unsigned partial{}, painted{};
    for (unsigned edge = 0; edge < 4; ++edge) {
        Art art;
        art.metrics.edge = edge;
        for (int i = 0; i < count; ++i) {
            auto tile = decoded;
            tile.label = L"Recent application with a long synthetic title";
            tile.count = i % 3;
            tile.active = i == 5;
            tile.attention = i == 3;
            art.tiles.push_back(std::move(tile));
        }
        const auto dpi = edge % 2 ? 1.25f : 1.5f;
        const auto panel = layout::place({0, 0, 3840, 2160}, dpi, count, 0, art.metrics).panel;
        const auto layer = layout::overlayRect(panel, dpi, art.metrics);
        const int w = layer.right - layer.left, h = layer.bottom - layer.top;
        const RECT whole{0, 0, w, h};
        std::vector<uint32_t> reused(w * h), expected(w * h);
        for (int step = 0; step <= 80; ++step) {
            const auto x = 47. + (20 - std::abs(std::min(step, 40) - 20)) * 20;
            art.hovered = step < 60 ? int((x - layout::padding) / layout::pitch) : -1;
            art.focused = step >= 60 && step < 70 ? count - 1 : -1;
            if (step == 47) layout::setPressed(art, 0, false);
            if (step == 52) layout::setPressed(art, -1, false);
            layout::advance(art, dpi, x * dpi, 6.25, false);
            const auto dirty = repaintArt(reused.data(), w, h, dpi, art);
            if (art.motionChanged == !!IsRectEmpty(&dirty)) return false;
            if (!IsRectEmpty(&dirty)) {
                ++painted;
                if (!EqualRect(&dirty, &whole)) ++partial;
            }
            std::fill(expected.begin(), expected.end(), 0u);
            paintArt(expected.data(), w, h, dpi, art);
            if (expected != reused) {
                const auto mismatch = std::mismatch(expected.begin(), expected.end(), reused.begin());
                const auto offset = mismatch.first - expected.begin();
                std::fprintf(stderr, "Dock dirty paint mismatch edge=%u step=%d at (%td,%td) %08x vs %08x\n",
                             edge, step, offset % w, offset / w, *mismatch.first, *mismatch.second);
                return false;
            }
        }
        layout::advance(art, dpi, {}, 0, false, true);
        repaintArt(reused.data(), w, h, dpi, art);
        layout::advance(art, dpi, {}, 6.25, false);
        const auto idle = repaintArt(reused.data(), w, h, dpi, art);
        if (!IsRectEmpty(&idle)) return false;
    }
    std::printf("Dock dirty paint: 4 edges, %u/%u partial paints, 160 Hz step, full reference matched\n",
                partial, painted);
    return partial && partial < painted;
}

int exercise()
{
    IconCache cache([](const IconSource&, int size) {
        ++decodes;
        return decodeIcon(LoadIconW(nullptr, IDI_APPLICATION), size);
    });
    cache.start(nullptr);
    std::vector<IconSource> sources;
    for (unsigned i = 0; i < apps; ++i) sources.push_back({256 + i, i + 1, nullptr, 0});
    const auto startDecode = Clock::now();
    do {
        cache.update(sources, 75, GetTickCount64());
        if (micros(startDecode) > 5000000) return 1;
        if (cache.busy()) Sleep(1);
    } while (cache.busy());
    if (decodes != apps || cache.bytes() != size_t(apps) * 75 * 75 * 4) return 1;
    std::printf("Dock profile cold decodes=%d cached_bytes=%zu\n", decodes.load(), cache.bytes());
    Art art;
    for (const auto& src : sources)
        art.tiles.push_back({src.app, L"Vitra", 1, false, cache.find(src.app)});
    std::vector<uint32_t> pixels(width * height);
    std::vector<double> times;
    DWORD handles{};
    for (int i = -8; i < frames; ++i) {
        if (i == 0) handles = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        const auto time = Clock::now();
        // A continuous, reversible sweep exercises the app path between slot
        // centres as well as the old four-icon cache workload at 125% scale.
        const int pos = 24 - std::abs((i + frames) % 48 - 24);
        const LONG x = std::lround(1.25 * (47 + pos * layout::pitch / 8));
        art.hovered = layout::hit({x, 50}, art, 1.25f);
        layout::advance(art, 1.25f, x, 16, false);
        std::fill(pixels.begin(), pixels.end(), 0u);
        paintArt(pixels.data(), width, height, 1.25f, art);
        if (i >= 0) times.push_back(micros(time));
        if (i % 12 == 0) cache.update(sources, 75, GetTickCount64());
    }
    if (cache.busy() || decodes != apps ||
        GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS) > handles + 1) return 1;
    // A broken GDI+ view could silently draw the placeholder on every hit.
    // Repaint the same frame with only the first tile's pixels removed.
    std::vector<uint32_t> fallback(width * height);
    art.tiles.front().icon = {};
    paintArt(fallback.data(), width, height, 1.25f, art);
    if (pixels == fallback) {
        std::fputs("Cached icon did not replace the fallback tile\n", stderr);
        return 1;
    }
    art.tiles.front().icon = cache.find(sources.front().app);
    std::puts("Dock profile warm decodes=0");
    art.hovered = -1;
    int settling = 0, skipped = 0;
    while (layout::advance(art, 1.25f, std::nullopt, 16, false)) {
        if (!art.motionChanged) ++skipped;
        if (++settling > 60) return 1;
    }
    if (layout::advance(art, 1.25f, std::nullopt, 16, false) || art.motionChanged || !skipped) return 1;
    std::printf("Dock profile wave settled frames=%d redundant paints avoided=%d\n", settling, skipped);
    // Drive V through hover, press, release and leave. Include a quiet tail
    // to catch springs that never stop requesting frames or touching pixels.
    int paints = 0;
    for (int i = 0; i < frames; ++i) {
        if (i == 0) art.hovered = apps;
        if (i == 12) layout::setPressed(art, apps, false);
        if (i == 16) layout::setPressed(art, -1, false);
        if (i == 24) art.hovered = -1;
        const auto moving = layout::advance(art, 1.25f, std::nullopt, 16, false);
        if (i >= 48 && (moving || art.motionChanged)) return 1;
        if (!art.motionChanged) continue;
        std::fill(pixels.begin(), pixels.end(), 0u);
        paintArt(pixels.data(), width, height, 1.25f, art);
        ++paints;
    }
    if (paints < 4 || decodes != apps || GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS) > handles + 1)
        return 1;
    std::printf("Dock profile menu and press paints=%d idle paints=0\n", paints);
    if (!reducedFeedback(art, true) || !reducedFeedback(art, false)) {
        std::fputs("Reduced motion lost label, focus, press or running-state feedback\n", stderr);
        return 1;
    }
    std::puts("Dock reduced motion: stable icons, labels, focus and press feedback passed");
    if (!partialOverlay(art.tiles.front())) return 1;
    std::sort(times.begin(), times.end());
    std::printf("Dock profile hover frames=%d p50_us=%.1f p95_us=%.1f dynamic_draws=%d\n",
                frames, times[frames/2], times[(frames * 95 - 1) / 100], frames * apps);
    Catalog catalog;
    catalog.scan();
    const auto start = Clock::now();
    for (int i = 0; i < scans; ++i) catalog.scan();
    std::printf("Dock profile scans=%d mean_us=%.1f\n", scans, micros(start) / scans);
    return 0;
}

int main()
{
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    Gdiplus::GdiplusStartupInput options;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token, &options, nullptr) != Gdiplus::Ok) return 1;
    const int result = exercise();
    Gdiplus::GdiplusShutdown(token);
    CoUninitialize();
    return result;
}
