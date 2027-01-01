#include "fixture.h"
#include "e15/g/layers.h"
#include "e15/g/timing.h"
#include "dock/layout.h"
#include "host/backdrop.h"
#include <cstring>
#include <vector>

namespace {
using namespace vitra;
using namespace vitra::e15;
using namespace fixture;
using Image = std::vector<std::uint32_t>;
constexpr SIZE extent{1920, 1080};
constexpr Context context{1, 2, 3, 4};
constexpr VgCmd params{sizeof(VgCmd), VG_SYNC, 1, 4, VG_ALLOW, VG_CLEAR,
                       .895f, .045f, 19.f, .84f, .17f, 27.f, 21.f, .5f, 0xadd6ff};

std::uint64_t area(RECT r) { return std::uint64_t(r.right - r.left)*(r.bottom - r.top); }

// Test-only staging read, outside the CPU and GPU timing spans. Same WARP
// offscreen path and BGRA row-pitch handling as desktop.damage and dock.4k.
Image readback(const Lens& lens)
{
    const auto& gpu = lens.gpu();
    D3D11_TEXTURE2D_DESC desc{};
    lens.offscreen()->GetDesc(&desc);
    desc.BindFlags = desc.MiscFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    winrt::com_ptr<ID3D11Texture2D> staging;
    winrt::check_hresult(gpu.device->CreateTexture2D(&desc, nullptr, staging.put()));
    gpu.context->CopyResource(staging.get(), lens.offscreen());
    Image out(size_t(desc.Width)*desc.Height);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    winrt::check_hresult(gpu.context->Map(staging.get(), 0, D3D11_MAP_READ, 0, &mapped));
    for (UINT y = 0; y < desc.Height; ++y)
        std::memcpy(out.data() + size_t(y)*desc.Width, static_cast<BYTE*>(mapped.pData) + y*mapped.RowPitch,
                    desc.Width*4);
    gpu.context->Unmap(staging.get(), 0);
    return out;
}

void replay()
{
    Lens lens(nullptr, nullptr);
    const auto& gpu = lens.gpu();
    const auto grid = makeBackdrop(extent.cx, extent.cy, 1);
    const D3D11_TEXTURE2D_DESC desc{UINT(extent.cx), UINT(extent.cy), 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM,
                                   {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE};
    const D3D11_SUBRESOURCE_DATA data{grid.data(), UINT(extent.cx)*4, 0};
    winrt::com_ptr<ID3D11Texture2D> source;
    winrt::check_hresult(gpu.device->CreateTexture2D(&desc, &data, source.put()));

    Geometry dockFace;
    dockFace.area = {0, 0, extent.cx, extent.cy - 40};
    dockFace.dock = true;
    dockFace.scale = dockFace.workScale = 1.f;
    dockFace.radiusDip = params.radius;
    dockFace.panel = dock::layout::place(dockFace.area, 1.f, 4, 0).panel;
    const auto bounds = region(dockFace, extent, true);
    const auto strip = bounds.storage;
    LastFrame cache, full;
    LayerTrace trace(Layer::Glass);
    auto update = cache.copy(gpu, source.get(), strip);
    const auto look = resolve(context, Style::Theme, params, {context, true, true, true, cache.covers(bounds.view)});
    LayerState state{context, dockFace, look};
    const auto draw = [&](const Geometry& face, const LastFrame& frame) {
        check(frame.covers(region(face, extent, false).view), "missing sampling guard");
        check(lens.drawDesktop(face, look.material, frame.get(), look.params, frame.origin()), "WARP draw");
    };
    const auto compare = [&](const Geometry& face, const LastFrame& frame) {
        draw(face, frame);
        auto pixels = readback(lens);
        full.copy(gpu, source.get());
        draw(face, full);
        check(pixels == readback(lens), "cropped result diverged from full-frame reference");
        return pixels;
    };
    auto plan = trace.begin(state, update);
    check(plan.draw() && update.pixels == area(strip), "strip seed");
    const auto original = compare(dockFace, cache);
    trace.finish(plan.frame, context, nowUs(), Outcome::Submitted);

    // The existing MacDock/Rust policy supplies pre-clipped plans in production.
    // Here both updates affect the same borrowed texture. No WGC or new source.
    const auto patch = [&](int cx, std::uint32_t color, bool visible) {
        const int cy = (dockFace.panel.top + dockFace.panel.bottom)/2;
        RECT box{cx - 20, cy - 10, cx + 20, cy + 10}, intersection{};
        check(bool(IntersectRect(&intersection, &box, &bounds.view)) == visible, "wrong test patch");
        const Image pixels(size_t(area(box)), color);
        const D3D11_BOX dirty{UINT(box.left), UINT(box.top), 0, UINT(box.right), UINT(box.bottom), 1};
        gpu.context->UpdateSubresource(source.get(), 0, &dirty, pixels.data(), 40*4, 0);
        OffsetRect(&box, -strip.left, -strip.top);
        VgCopyPlan changes{1, UINT(visible), {}};
        changes.local.count = 1;
        changes.local.areas[0] = asArea(box);
        return changes;
    };
    update = cache.copy(gpu, source.get(), strip, {1, 0, {}});
    plan = trace.begin(state, update);
    check(!plan.draw() && !update.pixels, "idle work");
    trace.finish(plan.frame, context, nowUs(), Outcome::Skipped);
    auto moved = dockFace;
    OffsetRect(&moved.panel, -600, 0);
    const auto old = compare(moved, cache);
    update = cache.copy(gpu, source.get(), strip, patch(360, 0xff00ff11, false));
    plan = trace.begin(state, update);
    const auto copyOnly = trace.finish(plan.frame, context, nowUs(), Outcome::Skipped);
    check(copyOnly && copyOnly->copiedBytes == 3200 && !plan.draw() && !copyOnly->submitted,
          "copy-only promoted to submit");
    check(compare(dockFace, cache) == original, "unrelated pixels changed");

    CpuTimes cpu;
    GpuTimer timer;
    const bool observing = timer.initialize(gpu) && timer.start(plan.frame + 1);
    const auto local = patch(960, 0xffff2200, true);
    timer.mark(Stage::Copy, false);
    const auto start = nowUs();
    update = cache.copy(gpu, source.get(), strip, local);
    cpu.record(Stage::Copy, start, nowUs());
    timer.mark(Stage::Copy, true);
    plan = trace.begin(state, update);
    check(plan.reasons == Reason::Damage && update.pixels == 800, "local work");
    timer.mark(Stage::Draw, false);
    const auto drawing = nowUs();
    draw(dockFace, cache);
    const auto submitted = nowUs();
    cpu.record(Stage::Draw, drawing, submitted);
    timer.mark(Stage::Draw, true);
    timer.end();
    const auto sample = trace.finish(plan.frame, context, submitted, Outcome::Submitted);
    const auto actual = readback(lens);
    full.copy(gpu, source.get());
    draw(dockFace, full);
    check(sample && sample->submitted && sample->copiedBytes == 3200 && actual != original &&
          actual == readback(lens), "incremental pixels or submission");
    const auto result = timer.poll();
    if (result && result->measured) {
        check(result->frame == sample->frame && (*result->measured)[Stage::Copy] &&
              (*result->measured)[Stage::Draw] && !(*result->measured)[Stage::Mips], "GPU attribution");
        std::printf("WARP gpu_copy_us=%.3f gpu_draw_us=%.3f\n",
                    *(*result->measured)[Stage::Copy], *(*result->measured)[Stage::Draw]);
    } else {
        std::printf("WARP GPU stages unmeasured (%s)\n", !observing ? "unsupported" : result ? "invalid" : "pending");
    }
    std::printf("WARP cpu_copy_us=%.0f cpu_draw_us=%.0f copy_only_bytes=3200 local_bytes=3200 display=unmeasured\n",
                *cpu.measured[Stage::Copy], *cpu.measured[Stage::Draw]);

    state.geometry = moved;
    plan = trace.begin(state);
    check(plan.reasons == Reason::Geometry && compare(moved, cache) != old, "static move revealed stale patch");
    trace.finish(plan.frame, context, nowUs(), Outcome::Submitted);
    // Reuse the very same texture for separated consumers. Do not bridge the
    // empty desktop between them or borrow the Dock strip for the opposite edge.
    std::uint64_t allocated = area(strip);
    LastFrame top, clock, calendar;
    const auto consumer = [&](LastFrame& snapshot, RECT panel) {
        auto face = dockFace;
        face.panel = panel;
        const auto r = region(face, extent, false);
        check(EqualRect(&r.view, &r.storage), "oversized tile");
        allocated += snapshot.copy(gpu, source.get(), r.storage).pixels;
        compare(face, snapshot);
    };
    consumer(top, {480, 12, 1440, 48});
    consumer(clock, {24, 104, 336, 296});
    consumer(calendar, {1560, 250, 1880, 530});
    check(allocated < area({0, 0, extent.cx, extent.cy}) && !cache.covers({480, 12, 1440, 48}),
          "separated regions collapsed or wrong coverage");
    const auto clear = trace.cancel();
    for (auto frame : {&top, &clock, &calendar, &cache, &full}) {
        frame->clear();
        check(!frame->get(), "retained texture");
    }
    check(!IsRectEmpty(&clear) && resolve(context, Style::Glass, params, {}).material == Material::Solid,
          "stop fallback");
    std::printf("WARP four regions bytes=%llu exact BGRA match on synthetic desktop\n", allocated*4);
}
} // namespace

int main()
try {
    winrt::init_apartment();
    replay();
    winrt::uninit_apartment();
    return 0;
} catch (const winrt::hresult_error& e) {
    std::fprintf(stderr, "WARP HRESULT 0x%08X\n", unsigned(e.code()));
    return 1;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
