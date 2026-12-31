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
