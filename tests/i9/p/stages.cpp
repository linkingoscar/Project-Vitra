// Same offscreen Lens/LastFrame and 8-pin input as the historical matrix.
// This experiment is isolated from the matrix timing and visual oracle.
#include "../../e15/p/warp.h"
#include "probe.h"
#include "i9/contracts.h"
#include "e15/i/widgets.h"
#include "icon_pack.h"
#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>

namespace {
using namespace perf;
using namespace vitra::e15;
using namespace i91;
using vitra::e15::g::Durations;
constexpr unsigned frames = 24;
constexpr std::array parts{Stage::Source, Stage::Copy, Stage::Backdrop,
                           Stage::Prepare, Stage::Mips, Stage::Draw};

struct Sample {
    Probe probe;
    Durations gpu;
    const char* status{"unmarked"};
    uint64_t frame{}, step{}, at{}, copied{}, paintBytes{}, roiPixels{};
    double sourceWait{}, flush{}, icons{}, wait{}, elapsed{};
};

void duration(std::ostream& out, std::optional<double> value)
{
    out << ',';
    if (value) out << *value;
}

void write(std::ostream& out, const Sample& s, Tier tier, bool marked, bool sharp)
{
    out << tier.name << ',' << (sharp ? "sharp" : "clear") << ',' << marked << ',' << s.frame
        << ',' << s.step << ',' << s.at << ',' << s.copied;
    if (marked) out << ',' << s.probe.roiBytes << ',' << s.probe.edgeBytes << ',' << s.probe.mipCount
                    << ',' << s.probe.levels;
    else out << ",,,,";
    out << ',' << s.roiPixels << ',' << s.paintBytes << ',' << s.sourceWait << ',' << s.flush << ','
        << s.icons << ',' << s.wait << ',' << s.elapsed << ',' << s.status;
    for (auto part : parts) duration(out, s.probe.cpu.measured[part]);
    for (auto part : parts) duration(out, s.gpu[part]);
    out << '\n';
}

// The Producer completion point belongs to the existing offline harness.
// Only poll query results at subsequent frames; query availability must never
// add a wait, flush, or retry to the sampling path.
Pixels trace(Lens& lens, const Producer& source, Tier tier, std::ostream& out,
             bool marked, bool sharp)
{
    auto art = pins();
    Geometry geo;
    geo.area = tier.work();
    geo.scale = geo.workScale = tier.scale;
    geo.dock = true;
    geo.radiusDip = 27;
    geo.panel = layout::place(geo.area, tier.scale, 8, 0, art.metrics).panel;
    const auto bounds = captureArea(geo, {tier.width, tier.height});
    const auto overlay = layout::overlayRect(geo.panel, tier.scale, art.metrics);
    Pixels layer(pixels(overlay));
    const VgCmd params{sizeof(VgCmd), VG_SYNC, 1, 1, VG_ALLOW, VG_CLEAR,
                       .895f, sharp ? 0.f : .045f, 19.f, .84f, .17f, 27.f, 21.f, .5f, theme::glassTint(0xadd6ff)};
    auto scale = [&](RECT r) {
        return RECT{r.left*tier.width/3840, r.top*tier.height/2160,
                    r.right*tier.width/3840, r.bottom*tier.height/2160};
    };
    auto doc = scale(synthetic4k::document), video = scale(synthetic4k::video);
    doc.bottom = std::min(doc.bottom, bounds.storage.top);
    video.bottom = std::min(video.bottom, bounds.storage.top);
    const auto dirty = scale(synthetic4k::silk);
    RECT local = dirty;
    OffsetRect(&local, -bounds.storage.left, -bounds.storage.top);
    VgCopyPlan plan{};
    plan.valid = plan.redraw = 1;
    plan.local.count = 1;
    plan.local.areas[0] = asArea(local);
    const auto& gpu = lens.gpu();
    LastFrame cache;
    source.reset();
    cache.copy(gpu, source.frame.get(), bounds.storage);
    const auto draw = [&] {
        check(lens.drawDesktop(geo, Material::Clear, cache.get(), params, cache.origin()), "offscreen submit");
    };
    draw();
    source.submit();
    source.wait();
    GpuTimer timer;
    const bool available = marked && timer.initialize(gpu);
    std::array<Sample, frames> samples{};
    auto poll = [&] {
        while (auto next = timer.poll()) {
            check(next->frame && next->frame <= frames, "GPU frame ID");
            auto& s = samples[next->frame-1];
            check(s.frame == next->frame && std::string_view(s.status) == "tail", "GPU frame mismatch");
            if (!next->measured) {
                s.status = FAILED(gpu.device->GetDeviceRemovedReason()) ? "device-lost" : "disjoint-or-invalid";
            } else {
                s.gpu = *next->measured;
                s.status = "valid";
                for (auto part : parts) {
                    const bool expected = !sharp || (part != Stage::Prepare && part != Stage::Mips);
                    if (expected != s.gpu[part].has_value()) s.status = "incomplete";
                }
            }
        }
    };
    FrameSample previous{};
    for (unsigned i = 0; i < frames; ++i) {
        auto& s = samples[i];
        s.frame = i+1;
        const int step = 1 + int(i/3) * (tier.size()/8) + int(i%3);
        s.step = step;
        if (available) poll();
        if (marked) {
            active = &s.probe;
            if (!available) s.status = "unavailable";
            else if (timer.start(s.frame)) {
                s.status = "tail";
                s.probe.timer = &timer;
            } else s.status = "slots-full";
        }
        {
            Span span(Stage::Source);
            const int dx = std::lround(step * 320. * tier.width / (3840. * tier.hz));
            const int dy = std::lround(step * 480. * tier.height / (2160. * tier.hz));
            source.scroll(doc, dy, true);
            source.scroll(video, dx);
            source.scroll(dirty, dx);
        }
        const auto prepared = nowUs();
        source.submit();
        source.wait();
        const auto begin = nowUs();
        s.sourceWait = double(begin-prepared);
        CopyResult copy{};
        {
            Span span(Stage::Copy);
            copy = cache.copy(gpu, source.frame.get(), bounds.storage, plan);
        }
        check(copy.redraw && copy.pixels == pixels(dirty), "copy volume");
        draw();
        if (s.probe.timer) timer.end();
        active = nullptr;
        const auto submit = nowUs();
        source.submit();
        const auto paint = nowUs();
        advance(art, tier, step, !i);
        const auto painted = repaintArt(layer.data(), widthOf(overlay), heightOf(overlay), tier.scale, art, !i);
        const auto done = nowUs();
        source.wait();
        s.at = nowUs();
        s.elapsed = double(s.at-begin);
        s.flush = double(paint-submit);
        s.icons = double(done-paint);
        s.wait = double(s.at-done);
        s.copied = copy.pixels*4;
        s.paintBytes = pixels(painted)*4;
        s.roiPixels = pixels(surfaceBounds(geo));
        if (marked) {
            check(s.probe.roiBytes > 0 && s.probe.mipCount == unsigned(!sharp) &&
                  (sharp || s.probe.levels > 1), "unexpected ROI or mip work");
            for (auto part : parts)
                check(s.probe.cpu.measured[part].has_value() ==
                      (!sharp || (part != Stage::Mips && part != Stage::Prepare)), "missing CPU marker");
        }
        const FrameSample event{s.frame, s.at, Layer::Glass, Reason::Damage, s.copied, true};
        const vitra::i9::Measurement observation{1, 1, 1, 1, event, s.probe.mipCount, uint64_t(s.icons), 1, 0};
        check(observation.usable() && (!i || follows(previous, event)), "C10 stream identity");
        previous = event;
    }
    if (available) poll();
    const auto glass = source.read(lens.offscreen());
    for (const auto& s : samples) write(out, s, tier, marked, sharp);
    Pixels reference(layer.size());
    paintArt(reference.data(), widthOf(overlay), heightOf(overlay), tier.scale, art);
    check(reference == layer, "partial icon mismatch");
    return glass;
}

// Encode fixture PNGs outside all timed intervals. Cold lookups use the same
// bounded PNG reader, decoder and aspect-preserving scaler as a local pack.
struct Pictures {
    std::array<IconSource, 32> sources{};
    const std::filesystem::path folder = std::filesystem::current_path() /
        (L"I91Pictures-" + std::to_wstring(GetCurrentProcessId()));

    void create()
    {
        constexpr CLSID encoder{0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
        check(CreateDirectoryW(folder.c_str(), nullptr) != FALSE, "private PNG directory");
        for (int i = 0; i < 32; ++i) {
            auto& source = sources[i];
            source.style = IconSource::Style::Pack;
            source.picture = (folder / (std::to_wstring(i) + L".png")).native();
            const int w = i%3 == 1 ? 32 : 64;
            const int h = i%3 == 2 ? 32 : 64;
            Gdiplus::Bitmap bitmap(w, h, PixelFormat32bppARGB);
            {
                Gdiplus::Graphics g(&bitmap);
                Gdiplus::SolidBrush left(Gdiplus::Color(128, 112, 218, BYTE(80 + i)));
                Gdiplus::SolidBrush right(Gdiplus::Color(255, 151, 100, BYTE(65 + i)));
                check(g.Clear(Gdiplus::Color(0, 0, 0, 0)) == Gdiplus::Ok &&
                      g.FillRectangle(&left, 4, 4, w/2-4, h-8) == Gdiplus::Ok &&
                      g.FillRectangle(&right, w/2, 4, w/2-4, h-8) == Gdiplus::Ok, "paint alpha PNG");
            }
            check(bitmap.Save(source.picture.c_str(), &encoder) == Gdiplus::Ok, "encode alpha PNG");
        }
    }

    ~Pictures()
    {
        for (const auto& source : sources)
            if (!source.picture.empty()) DeleteFileW(source.picture.c_str());
        if (!sources.front().picture.empty()) RemoveDirectoryW(folder.c_str());
    }
};

void verifyBitmap(const atrium::IconImage& image, int index, int target)
{
    check(!image.Empty() && image.width == target && image.height == target, "decoded PNG extent");
    const auto alpha = [&](int x, int y) {
        return image.Data()[(y*target+x)*4 + 3];
    };
    const auto half = alpha(3*target/8, target/2);
    check(alpha(0, 0) == 0 && half >= 124 && half <= 132 && alpha(5*target/8, target/2) >= 250,
          "decoded PNG alpha");
    check((alpha(target/5, target/2) == 0) == (index%3 == 1) &&
          (alpha(5*target/8, target/5) == 0) == (index%3 == 2), "decoded PNG aspect ratio");
}

void bitmaps()
{
    Pictures pictures;
    pictures.create();
    auto out = csv("i91-observe/bitmaps.csv",
        "items,dpi,step,misses,hits,cache_bytes,lookup_us,foreground_us,paint_bytes,png_verified");
    for (int count : {8, 16, 32}) {
        atrium::AppIconCache cache;
        for (int dpi : {96, 120, 144, 192, 96}) {
            Tier t{"bitmap", 7680, 2160, 60, dpi/96.f};
            Art art;
            art.live = true;
            art.tiles.resize(count);
            const auto width = int(std::ceil(art.metrics.peak()*t.scale));
            const auto bounds = layout::place(t.work(), t.scale, count, 0, art.metrics).panel;
            const auto overlay = layout::overlayRect(bounds, t.scale, art.metrics);
            Pixels layer(pixels(overlay));
            for (int step = 1; step <= 8; ++step) {
                unsigned misses{};
                const auto begin = nowUs();
                for (int i = 0; i < count; ++i) {
                    const atrium::IconKey key{std::to_wstring(i), width};
                    if (!cache.icons.contains(key)) {
                        cache.InsertIcon(key, loadDecoratedIcon(pictures.sources[i], width));
                        ++misses;
                    }
                    auto& tile = art.tiles[i];
                    tile.app = i+1;
                    tile.icon = cache.icons.at(key).image;
                }
                const auto paint = nowUs();
                advance(art, t, step, step == 1);
                const auto painted = repaintArt(layer.data(), widthOf(overlay), heightOf(overlay), t.scale, art, step == 1);
                const auto end = nowUs();
                check(!misses || (step == 1 && misses == unsigned(count)), "cold/warm cache");
                unsigned verified{};
                if (misses)
                    for (int i = 0; i < count; ++i) {
                        verifyBitmap(art.tiles[i].icon, i, width);
                        ++verified;
                    }
                if (step == 1 || step == 8) {
                    Pixels reference(layer.size());
                    paintArt(reference.data(), widthOf(overlay), heightOf(overlay), t.scale, art);
                    check(reference == layer, "bitmap repaint mismatch");
                }
                out << count << ',' << dpi << ',' << step << ',' << misses << ',' << count-misses << ','
                    << cache.cacheBytes << ',' << paint-begin << ',' << end-paint << ',' << pixels(painted)*4
                    << ',' << verified << '\n';
            }
        }
    }
    out.close();
}

void widgets()
{
    const auto owner = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP | WS_VISIBLE,
                                       0, 0, 124, 40, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    check(owner != nullptr, "widget owner");
    const auto button = CreateWindowExW(0, L"BUTTON", L"Time", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                                         12, 4, 96, 30, owner, nullptr, GetModuleHandleW(nullptr), nullptr);
    check(button != nullptr, "widget anchor");
    auto out = csv("i91-observe/widgets.csv",
        "round,layer,theme,dpi,draw_us,upload_us,elapsed_us,frame,reason,area_px,subscribers");
    auto lifetime = csv("i91-observe/lifecycle.csv",
        "round,create_us,open_us,theme_us,teardown_us,retired_gdi,retired_user");
    constexpr std::array items{
        vitra::e15::Placement{1, 1, Surface::Clock, 16, 16, 312, 192},
        vitra::e15::Placement{2, 1, Surface::Calendar, 340, 16, 320, 280}
    };
    for (unsigned round = 1; round <= 6; ++round) {
        const unsigned dpi = round % 2 ? 120u : 144u;
        const Context ctx{1, 1, 1, round};
        const auto start = nowUs();
        Widgets views;
        WidgetRoutes routes;
        FrameSample latest{};
        uint64_t current{};
        routes.sample = [&](uint64_t id, FrameSample sample) {
            if (id == current) latest = sample;
        };
        check(views.create(owner, std::move(routes)), "create UI");
        const auto update = [&] {
            return views.update(ctx, {0, 0, 1100, 610}, dpi, items, true, false, false);
        };
        check(update() && views.subscriptions() == 3, "real widget layout");
        const auto created = nowUs();
        check(views.openCalendar(button, button) && views.subscriptions() == 4, "calendar popup");
        const auto popup = views.popup();
        views.dismiss();
        const auto opened = nowUs();
        theme::select(round%2);
        views.refresh();
        check(update() && views.subscriptions() == 3, "theme");
        const auto changed = nowUs();
        for (const auto& item : items) {
            const auto target = views.window(item.id);
            const auto clock = item.kind == Surface::Clock;
            RECT rect{};
            check(target && IsWindowVisible(target) && GetWindowRect(target, &rect), "visible widget");
            current = item.id;
            latest = {};
            Probe probe;
            active = &probe;
            const auto begin = nowUs();
            SendMessageW(target, WM_KEYDOWN, clock ? VK_RETURN : VK_NEXT, 0);
            const auto done = nowUs();
            active = nullptr;
            check(validSample(latest) && latest.submitted && latest.frame && latest.timeUs >= begin &&
                  latest.timeUs <= done && latest.layer == (clock ? Layer::Clock : Layer::Calendar) &&
                  probe.cpu.measured[Stage::Draw] && probe.cpu.measured[Stage::Upload], "submission receipt");
            out << round << ',' << (clock ? "clock" : "calendar") << ',' << theme::mode() << ',' << dpi
                << ',' << *probe.cpu.measured[Stage::Draw] << ',' << *probe.cpu.measured[Stage::Upload]
                << ',' << done-begin << ',' << latest.frame << ',' << unsigned(latest.reasons)
                << ',' << pixels(rect) << ',' << views.subscriptions() << '\n';
        }
        const auto end = nowUs();
        const auto clock = views.window(1), calendar = views.window(2);
        views.suspend();
        check(!views.subscriptions() && !IsWindowVisible(popup), "subscriptions not released");
        views.shutdown();
        check(!IsWindow(popup) && !IsWindow(clock) && !IsWindow(calendar), "widget window leak");
        lifetime << round << ',' << created-start << ',' << opened-created << ',' << changed-opened << ','
                 << nowUs()-end << ',' << GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS) << ','
                 << GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS) << '\n';
    }
    check(DestroyWindow(owner), "widget cleanup");
    lifetime.close();
    out.close();
}

void run()
{
    {
        auto out = csv("i91-observe/stages.csv",
            "tier,scene,marked,frame,step,time_us,copy_bytes,roi_bytes,edge_bytes,mip_calls,mip_levels,"
            "target_px,paint_bytes,producer_flush_wait_us,flush_us,icons_us,wait_us,total_us,gpu_status,"
            "cpu_source_us,cpu_copy_us,cpu_backdrop_us,cpu_prepare_us,cpu_mips_us,cpu_draw_us,"
            "gpu_source_us,gpu_copy_us,gpu_backdrop_us,gpu_prepare_us,gpu_mips_us,gpu_draw_us");
        const auto desktop = synthetic4k::desktop();
        Lens lens(nullptr, nullptr);
        for (auto tier : tiers) {
            const Producer source(lens, tier, desktop);
            for (bool sharp : {false, true}) {
                const auto unmarked = trace(lens, source, tier, out, false, sharp);
                check(trace(lens, source, tier, out, true, sharp) == unmarked, "marker parity");
            }
        }
        out.close();
    }
    bitmaps();
    widgets();
    std::puts("I9.1 WARP CPU/GPU markers, clear/sharp parity, alpha bitmaps and widget submissions passed");
}
}

int main()
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    Gdiplus::GdiplusStartupInput setup;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token, &setup, nullptr) != Gdiplus::Ok) return 1;
    int status = 1;
    try {
        winrt::init_apartment();
        run();
        status = 0;
    } catch (const winrt::hresult_error& e) {
        std::fprintf(stderr, "I9.1 stages HRESULT 0x%08X\n", unsigned(e.code()));
    } catch (const std::exception& e) {
        std::fprintf(stderr, "I9.1 stages: %s\n", e.what());
    }
    Gdiplus::GdiplusShutdown(token);
    return status;
}
