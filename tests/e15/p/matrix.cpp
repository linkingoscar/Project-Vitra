#include "warp.h"
#include "e15/contracts.h"
#include <cstdio>
#include <string_view>

namespace {
using namespace perf;
using namespace vitra::e15;
constexpr int warm = 8, n = 160;

enum class Mode { Full, Strip, Local, Outside, Copy, Icons, Move };
constexpr const char* names[]{"full-control", "strip", "local", "outside", "copy-only", "icons", "move"};

struct Sample {
    int step;
    double source, glassCpu, icons, wait, total;
    uint64_t copy, paint;
    bool redraw;
    Reason reason;
};

void measure(Lens& lens, const Producer& source, Tier t, Mode mode, std::ostream& out)
{
    auto art = pins();
    Geometry g;
    g.area = t.work();
    g.workScale = g.scale = t.scale;
    g.dock = true;
    g.radiusDip = 27;
    const auto base = layout::place(g.area, t.scale, 8, 0, art.metrics).panel;
    g.panel = base;
    const auto bounds = captureArea(g, {t.width, t.height});
    const RECT screen{0, 0, t.width, t.height};
    const auto storage = mode == Mode::Full ? screen : bounds.storage;
    const auto overlay = layout::overlayRect(base, t.scale, art.metrics);
    Pixels layer(pixels(overlay));
    auto scale = [&](RECT r) {
        return RECT{r.left*t.width/3840, r.top*t.height/2160,
                    r.right*t.width/3840, r.bottom*t.height/2160};
    };
    auto doc = scale(synthetic4k::document);
    auto video = scale(synthetic4k::video);
    doc.bottom = std::min(doc.bottom, bounds.storage.top);
    video.bottom = std::min(video.bottom, bounds.storage.top);
    const auto silk = scale(synthetic4k::silk);
    const RECT hidden{64, silk.top, bounds.view.left - 8, silk.bottom};
    check(!IsRectEmpty(&hidden) && !IsRectEmpty(&doc) && !IsRectEmpty(&video) &&
          silk.left >= bounds.view.left && silk.right <= bounds.view.right &&
          silk.top >= bounds.view.top && silk.bottom <= bounds.view.bottom &&
          hidden.top >= bounds.storage.top, "invalid damage fixture");

    const bool moving = mode == Mode::Move, staticSource = moving || mode == Mode::Icons;
    const bool visible = mode == Mode::Full || mode == Mode::Strip || mode == Mode::Local;
    const auto dirty = mode == Mode::Copy ? hidden : silk;
    VgCopyPlan plan{};
    plan.valid = mode != Mode::Full && mode != Mode::Strip;
    if (mode == Mode::Local || mode == Mode::Copy) {
        auto relative = dirty;
        OffsetRect(&relative, -storage.left, -storage.top);
        plan.local.areas[0] = asArea(relative);
        plan.local.count = 1;
        plan.redraw = mode == Mode::Local;
    }
    const auto expected = !plan.valid ? pixels(storage) : plan.local.count ? pixels(dirty) : 0;
    const VgCmd params{sizeof(VgCmd), VG_SYNC, 1, 1, VG_ALLOW, VG_CLEAR,
                       .895f, .045f, 19.f, .84f, .17f, 27.f, 21.f, .5f, theme::glassTint(0xadd6ff)};
    const auto& gpu = lens.gpu();
    const auto draw = [&](const LastFrame& frame) {
        check(lens.drawDesktop(g, Material::Clear, frame.get(), params, frame.origin()), "glass draw failed");
    };
    source.reset();
    LastFrame cache;
    cache.copy(gpu, source.frame.get(), storage);
    const auto allocation = cache.get();
    draw(cache);
    const auto original = source.read(lens.offscreen());
    bool changed{};
    const auto seed = mode == Mode::Copy ? source.read(cache.get()) : Pixels{};
    std::array<Sample, n> samples{};
    for (int i = -warm; i < n; ++i) {
        // Eight 20-frame bursts stratified over the same 60 s as input.csv.
        const int step = i < 0 ? i + warm + 1 : 1 + i / 20 * (t.size()/8) + i % 20;
        if (moving) {
            g.panel = base;
            OffsetRect(&g.panel, std::lround((position(t, step) - .5)*t.width*.35), 0);
            check(cache.covers(captureArea(g, {t.width, t.height}).view), "move left cache");
        }
        const auto start = Clock::now();
        if (!staticSource) {
            // Same fractions of the desktop per second at every input rate.
            const int dx = std::lround(step * 320. * t.width / (3840. * t.hz));
            const int dy = std::lround(step * 480. * t.height / (2160. * t.hz));
            source.scroll(doc, dy, true);
            source.scroll(video, dx);
            if (visible || mode == Mode::Copy) source.scroll(dirty, dx);
            source.submit();
            source.wait();
        }
        const auto ready = Clock::now();
        const auto update = staticSource ? CopyResult{} : cache.copy(gpu, source.frame.get(), storage, plan);
        const bool redraw = update.redraw || moving, work = redraw || update.pixels;
        if (redraw) draw(cache);
        if (work) source.submit();
        const auto animate = Clock::now();
        advance(art, t, step, i == -warm);
        const auto painted = repaintArt(layer.data(), widthOf(overlay), heightOf(overlay), t.scale, art, i == -warm);
        const auto paintedAt = Clock::now();
        if (work) source.wait();
        const auto done = Clock::now();
        check(cache.get() == allocation && update.pixels == expected && update.redraw == visible,
              "unexpected transfer, draw or cache allocation");
        if (i < 0) continue;
        samples[i] = {step, Ms(ready-start).count(), Ms(animate-ready).count(),
                      Ms(paintedAt-animate).count(), work ? Ms(done-paintedAt).count() : 0.,
                      Ms(done-ready).count(), update.pixels*4, pixels(painted)*4, redraw,
                      moving ? Reason::Geometry : staticSource ? Reason::Idle : Reason::Damage};
        if (i == 0 || i == 80 || i == n-1) {
            const auto actual = source.read(lens.offscreen());
            if (!redraw) check(actual == original, "static glass changed");
            changed |= actual != original;
            LastFrame full;
            full.copy(gpu, source.frame.get());
            draw(full);
            check(actual == source.read(lens.offscreen()), "glass differs from full-frame reference");
            Pixels reference(layer.size());
            paintArt(reference.data(), widthOf(overlay), heightOf(overlay), t.scale, art);
            check(reference == layer, "partial icon repaint mismatch");
            if (mode == Mode::Copy && i == 0) {
                // Reveal the formerly invisible changed strip. The cached
                // pixels must match the producer even without a new frame.
                const auto updated = source.read(cache.get());
                const auto whole = source.read(full.get());
                check(updated != seed && std::equal(updated.begin(), updated.end(), whole.begin() + storage.top*t.width),
                      "unpainted copy missing from cache");
                OffsetRect(&g.panel, 64 - base.left, 0);
                draw(cache);
                const auto revealed = source.read(lens.offscreen());
                draw(full);
                check(revealed == source.read(lens.offscreen()), "stale glass after move");
                g.panel = base;
                draw(cache);
                check(source.read(lens.offscreen()) == original, "stale glass after return");
            }
        }
    }
    int paints{};
    for (const auto& s : samples) {
        paints += s.paint != 0;
        out << t.name << ',' << names[int(mode)] << ',' << s.step << ',' << s.source << ','
            << s.glassCpu << ',' << s.icons << ',' << s.wait << ',' << s.total << ',' << s.copy << ','
            << s.paint << ',' << s.redraw << ',' << uint32_t(s.reason) << ',' << pixels(storage)*4 << '\n';
    }
    check(changed == (visible || moving) && paints > 0, "missing or unexpected motion");
    std::printf("WARP %s %s n=160 copy_bytes/frame=%llu redraw=%d paints=%d parity=0/80/159\n",
                t.name, names[int(mode)], expected*4, (visible || moving) ? n : 0, paints);
}

void run(std::string_view trial)
{
    auto out = csv("warp.csv", "tier,scene,step,source_ms,glass_cpu_ms,icons_ms,wait_ms,total_ms,"
                               "copy_bytes,paint_bytes,redraw,reason,cache_bytes");
    const auto desktop = synthetic4k::desktop();
    Lens lens(nullptr, nullptr);
    for (const auto t : tiers) {
        if (!trial.empty() && t.hz != 160) continue;
        const Producer source(lens, t, desktop);
        for (const auto mode : {Mode::Full, Mode::Strip, Mode::Local, Mode::Outside,
                               Mode::Copy, Mode::Icons, Mode::Move}) {
            if (!trial.empty() && trial != names[int(mode)]) continue;
            measure(lens, source, t, mode, out);
        }
    }
    out.close();
}
}

int main(int argc, char** argv)
{
    if (argc > 2) return 2;
    Gdiplus::GdiplusStartupInput setup;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token, &setup, nullptr) != Gdiplus::Ok) return 1;
    int status = 1;
    try {
        winrt::init_apartment();
        run(argc == 2 ? argv[1] : "");
        status = 0;
    } catch (const winrt::hresult_error& e) {
        std::fprintf(stderr, "matrix HRESULT 0x%08X\n", unsigned(e.code()));
    } catch (const std::exception& e) {
        std::fprintf(stderr, "matrix: %s\n", e.what());
    }
    Gdiplus::GdiplusShutdown(token);
    return status;
}
