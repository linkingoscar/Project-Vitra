// Fixed synthetic hover workload. The runner only prints aggregate timings.
// This baseline commit includes the prototype implementation solely to time its private converter.
#include "art.cpp"
#include "catalog.h"
#include <algorithm>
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

double micros(Clock::time_point start)
{
    return std::chrono::duration<double, std::micro>(Clock::now() - start).count();
}

int exercise()
{
    const auto icon = LoadIconW(nullptr, IDI_APPLICATION); // System-owned test image.
    if (!icon) return 1;
    Gdiplus::Bitmap target(48, 48, PixelFormat32bppPARGB);
    Gdiplus::Graphics graphics(&target);
    const auto converting = Clock::now();
    for (int i = 0; i < frames * apps; ++i)
        if (!applicationIcon(graphics, icon, 75)) return 1;
    std::printf("Dock profile conversion_and_draw calls=%d mean_us=%.1f\n",
                frames * apps, micros(converting) / (frames * apps));
    Art art;
    for (int i = 0; i < apps; ++i)
        art.tiles.push_back({uint64_t(256 + i), L"Vitra", 1, false, icon});
    art.emphasis.resize(apps + 1);
    std::vector<uint32_t> pixels(width * height);
    std::vector<double> times;
    for (int i = -8; i < frames; ++i) {
        const auto time = Clock::now();
        art.hovered = ((i + frames) / 12) % apps;
        for (int j = 0; j <= apps; ++j) {
            int d = std::abs(j - art.hovered);
            float goal = d == 0 ? 1.f : d == 1 ? .22f : 0.f;
            auto& current = art.emphasis[j];
            current += (goal - current) * (1.f - std::exp(-16.f / 48.f));
            if (std::abs(current - goal) < .01f) current = goal;
        }
        std::fill(pixels.begin(), pixels.end(), 0u);
        paintArt(pixels.data(), width, height, 1.25f, art);
        if (i >= 0) times.push_back(micros(time));
    }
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
