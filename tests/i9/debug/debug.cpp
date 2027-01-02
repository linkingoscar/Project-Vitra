// Standalone WARP diagnostic. Deliberately bypass Lens device creation:
// its product device does not opt into the debug layers. Use the same
// LastFrame, material mapping, GlassRenderer and D2D overlay path.
#include "backdrop.h"
#include "last_frame.h"
#include "lens.h"

#include <d3d11sdklayers.h>
#include <dxgidebug.h>
#include <cstdio>
#include <map>
#include <stdexcept>

namespace {
using winrt::check_hresult;
using winrt::com_ptr;
using Counts = std::map<int, unsigned>;

void require(bool value, const char* reason)
{
    if (!value) throw std::runtime_error(reason);
}

// Never downgrade an operational failure to "not installed".
struct Unavailable { HRESULT hr; };
void component(HRESULT hr)
{
    if (hr == DXGI_ERROR_SDK_COMPONENT_MISSING || hr == E_NOINTERFACE ||
        hr == HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_DLL_NOT_FOUND))
        throw Unavailable{hr};
    check_hresult(hr);
}

// Only messages emitted by live-object reporting are counted as inventory.
// Read normal messages first, so a binding hazard cannot hide among the
// warnings intentionally emitted by ReportLive*.
template<typename Msg, typename Read>
Counts messages(const char* api, UINT64 n, Read get, bool inventory)
{
    Counts counts;
    bool good = true;
    for (UINT64 i = 0; i < n; ++i) {
        SIZE_T bytes{};
        check_hresult(get(i, nullptr, &bytes));
        require(bytes >= sizeof(Msg), "invalid diagnostic length");
        std::vector<BYTE> buf(bytes);
        auto* msg = reinterpret_cast<Msg*>(buf.data());
        check_hresult(get(i, msg, &bytes));
        const int severity = int(msg->Severity);
        if (severity <= int(D3D11_MESSAGE_SEVERITY_ERROR) ||
            (!inventory && severity == int(D3D11_MESSAGE_SEVERITY_WARNING))) {
            std::fprintf(stderr, "%s severity=%d id=%d %.*s\n", api, severity, int(msg->ID),
                         int(msg->DescriptionByteLength), reinterpret_cast<const char*>(msg->pDescription));
            good = false;
        }
        ++counts[int(msg->ID)];
    }
    require(good, "unexpected graphics diagnostic");
    return counts;
}

void print(const char* phase, const char* api, const Counts& counts)
{
    std::printf("%s %s report IDs:counts", phase, api);
    for (auto [id, n] : counts) std::printf(" %d:%u", id, n);
    std::puts("");
}

struct Dxgi {
    com_ptr<IDXGIDebug1> debug;
    com_ptr<IDXGIInfoQueue> queue;

    Dxgi()
    {
        component(DXGIGetDebugInterface1(0, IID_PPV_ARGS(debug.put())));
        component(DXGIGetDebugInterface1(0, IID_PPV_ARGS(queue.put())));
        queue->ClearStorageFilter(DXGI_DEBUG_ALL);
        queue->ClearRetrievalFilter(DXGI_DEBUG_ALL);
        check_hresult(queue->AddApplicationMessage(DXGI_INFO_QUEUE_MESSAGE_SEVERITY_INFO,
                                                    "Vitra DXGI queue probe"));
        require(!drain().empty(), "DXGI info queue unreadable");
    }

    Counts drain(bool inventory = false)
    {
        const auto count = queue->GetNumStoredMessagesAllowedByRetrievalFilters(DXGI_DEBUG_ALL);
        require(!queue->GetNumMessagesDiscardedByMessageCountLimit(DXGI_DEBUG_ALL) &&
                count == queue->GetNumStoredMessages(DXGI_DEBUG_ALL), "DXGI messages lost");
        auto result = messages<DXGI_INFO_QUEUE_MESSAGE>("DXGI", count,
            [&](UINT64 i, DXGI_INFO_QUEUE_MESSAGE* m, SIZE_T* n) {
                return queue->GetMessage(DXGI_DEBUG_ALL, i, m, n);
            }, inventory);
        queue->ClearStoredMessages(DXGI_DEBUG_ALL);
        return result;
    }

    Counts live(const char* phase)
    {
        drain();
        check_hresult(debug->ReportLiveObjects(DXGI_DEBUG_DXGI, DXGI_DEBUG_RLO_ALL));
        auto result = drain(true);
        print(phase, "DXGI", result);
        return result;
    }
};

struct Inventory {
    Counts d3d, dxgi;
    bool operator==(const Inventory&) const = default;
};

struct Fixture {
    Dxgi& dxgi;
    atrium::Gpu gpu;
    com_ptr<ID3D11Debug> debug;
    com_ptr<ID3D11InfoQueue> queue;

    explicit Fixture(Dxgi& x) : dxgi(x)
    {
        component(CreateDXGIFactory2(DXGI_CREATE_FACTORY_DEBUG, IID_PPV_ARGS(gpu.factory.put())));
        constexpr UINT flags = D3D11_CREATE_DEVICE_DEBUG | D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        constexpr D3D_FEATURE_LEVEL levels[]{D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
        component(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
                                    levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
                                    gpu.device.put(), nullptr, gpu.context.put()));
        require((gpu.device->GetCreationFlags() & flags) == flags, "debug device flags lost");
        component(gpu.device->QueryInterface(IID_PPV_ARGS(debug.put())));
        component(gpu.device->QueryInterface(IID_PPV_ARGS(queue.put())));
        // The SDK may pre-filter INFO, including application probes.
        // Read every severity in this disposable diagnostic process.
        queue->ClearStorageFilter();
        queue->ClearRetrievalFilter();
        check_hresult(queue->AddApplicationMessage(D3D11_MESSAGE_SEVERITY_INFO, "Vitra D3D11 queue probe"));
        std::printf("D3D11 queue stored=%llu denied=%llu\n", queue->GetNumStoredMessages(),
                    queue->GetNumMessagesDeniedByStorageFilter());
        require(!drain().empty(), "D3D11 info queue unreadable");
        std::puts("WARP D3D11_CREATE_DEVICE_DEBUG + DXGI_CREATE_FACTORY_DEBUG, both queues readable");
    }

    Counts drain(bool inventory = false)
    {
        const auto count = queue->GetNumStoredMessagesAllowedByRetrievalFilter();
        require(!queue->GetNumMessagesDiscardedByMessageCountLimit() &&
                count == queue->GetNumStoredMessages(), "D3D11 messages lost");
        auto result = messages<D3D11_MESSAGE>("D3D11", count,
            [&](UINT64 i, D3D11_MESSAGE* m, SIZE_T* n) {
                return queue->GetMessage(i, m, n);
            }, inventory);
        queue->ClearStoredMessages();
        return result;
    }

    Inventory snapshot(const char* phase)
    {
        // Empty bindings, finish outstanding GPU work, release the fence
        // and force deferred destruction before taking either inventory.
        gpu.context->ClearState();
        com_ptr<ID3D11Query> fence;
        const D3D11_QUERY_DESC desc{D3D11_QUERY_EVENT, 0};
        check_hresult(gpu.device->CreateQuery(&desc, fence.put()));
        gpu.context->End(fence.get());
        gpu.context->Flush();
        const auto deadline = GetTickCount64() + 5000;
        for (;;) {
            auto hr = gpu.context->GetData(fence.get(), nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH);
            check_hresult(hr);
            if (hr == S_OK) break;
            require(GetTickCount64() < deadline, "diagnostic fence timed out");
            SwitchToThread();
        }
        fence = nullptr;
        gpu.context->Flush();
        check_hresult(gpu.device->GetDeviceRemovedReason());
        drain();
        dxgi.drain();
        check_hresult(debug->ReportLiveDeviceObjects(D3D11_RLDO_DETAIL | D3D11_RLDO_IGNORE_INTERNAL));
        auto d = drain(true);
        dxgi.drain(true); // Some systems also mirror D3D output into DXGI.
        print(phase, "D3D11", d);
        return {d, dxgi.live(phase)};
    }
};

com_ptr<ID3D11Texture2D> source(const atrium::Gpu& gpu)
{
    constexpr UINT w = 512, h = 320;
    const auto pixels = vitra::makeBackdrop(w, h, 1);
    const D3D11_TEXTURE2D_DESC desc{w, h, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM,
                                   {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE};
    const D3D11_SUBRESOURCE_DATA data{pixels.data(), w*4, 0};
    com_ptr<ID3D11Texture2D> texture;
    check_hresult(gpu.device->CreateTexture2D(&desc, &data, texture.put()));
    return texture;
}

// Keep exactly one test reference across renderer destruction. Count the
// D2D objects separately: they are not D3D11 device children.
struct Ink {
    com_ptr<ID2D1Image> target;
    com_ptr<ID2D1SolidColorBrush> brush;
    com_ptr<ID2D1DeviceContext2> context;

    void draw(ID2D1DeviceContext2* dc)
    {
        context.copy_from(dc);
        dc->GetTarget(target.put());
        require(bool(target), "no D2D overlay target");
        check_hresult(dc->CreateSolidColorBrush(D2D1::ColorF(0x55f5d9, 1.f), brush.put()));
        dc->FillEllipse(D2D1::Ellipse({44, 44}, 5, 5), brush.get());
    }

    void finish()
    {
        require(target && brush && context, "D2D draw did not run");
        com_ptr<ID2D1Image> bound;
        context->GetTarget(bound.put());
        require(!bound, "D2D target still bound");
        const auto b = brush.detach()->Release();
        const auto t = target.detach()->Release();
        const auto c = context.detach()->Release();
        std::printf("D2D observed brush=1 target=1 context=1, remaining references %lu/%lu/%lu\n",
                    b, t, c);
        require(!b && !t && !c, "D2D foreground still referenced");
    }
};

void runFrame(const atrium::Gpu& gpu, bool dock, bool cancel)
{
    using Renderer = atrium::GlassRenderer;
    vitra::Geometry g;
    g.scale = g.workScale = 1;
    g.dock = dock;
    g.panel = {80, 80, 432, dock ? 160 : 240};
    const auto bounds = vitra::surfaceBounds(g);
    const VgCmd clear{sizeof(VgCmd), VG_SYNC, 1, 1, VG_ALLOW, VG_CLEAR,
                      .895f, .045f, 19.f, .84f, .17f, 27.f, 21.f, .5f, 0xadd6ff};
    Ink ink;
    {
        Renderer renderer(Renderer::Offscreen{}, gpu, bounds.right-bounds.left,
                          bounds.bottom-bounds.top, !dock, true, !dock);
        vitra::LastFrame cache;
        cache.copy(gpu, source(gpu).get());
        renderer.UpdateBackdrop(cache.get(), bounds.left, bounds.top);
        // Cancel the owned offscreen work after copying, before Present.
        // DesktopSession's UI/worker cancellation runs separately in i9.r.stop.
        if (cancel) {
            cache.clear();
            require(!cache.get() && !renderer.LastPresentDrewGlass(), "cancelled frame submitted");
            return;
        }
        std::function<void(ID2D1DeviceContext2*)> overlay;
        if (!dock) overlay = [&](auto* dc) { ink.draw(dc); };
        require(renderer.Ready() &&
                renderer.Present(vitra::mapMaterial(g, vitra::Material::Clear, clear), overlay) &&
                renderer.LastPresentDrewGlass() && !renderer.LastPresentBusy(), "WARP glass failed");
        cache.clear();
    }
    if (!dock) ink.finish();
}

void run()
{
    Dxgi dxgi;
    const auto start = dxgi.live("before-device");
    {
        Fixture f(dxgi);
        const auto base = f.snapshot("device+context+factory+diagnostics");
        require(!base.d3d.empty() && !base.dxgi.empty(), "missing live-object reports");
        // Demonstrate that retained *external* references trip both
        // comparisons before relying on the clean baseline.
        {
            auto retained = source(f.gpu);
            com_ptr<IDXGIFactory2> factory;
            check_hresult(CreateDXGIFactory2(DXGI_CREATE_FACTORY_DEBUG, IID_PPV_ARGS(factory.put())));
            const auto held = f.snapshot("retained-texture+factory");
            require(held.d3d != base.d3d && held.dxgi != base.dxgi, "live-object control missed");
        }
        require(f.snapshot("control-released") == base, "fixture did not recover");
        for (const char* phase : {"initial", "rebuild"}) {
            runFrame(f.gpu, true, false);
            require(f.snapshot("dock") == base, "Dock inventory changed");
            runFrame(f.gpu, false, true);
            require(f.snapshot("cancel") == base, "cancel inventory changed");
            runFrame(f.gpu, false, false);
            require(f.snapshot(phase) == base, "panel inventory changed");
        }
    }
    require(dxgi.live("after-device") == start, "DXGI inventory changed at exit");
    std::puts("03R WARP debug: controls detected, rendering/cancel/rebuild/exit balanced");
}
}

int main()
{
    try {
        winrt::init_apartment();
        run();
        return 0;
    } catch (const Unavailable& e) {
        std::fprintf(stderr, "D3D11/DXGI debug layer unavailable: 0x%08X\n", unsigned(e.hr));
        return 77;
    } catch (const winrt::hresult_error& e) {
        std::fprintf(stderr, "WARP debug HRESULT 0x%08X\n", unsigned(e.code()));
    } catch (const std::exception& e) {
        std::fprintf(stderr, "WARP debug: %s\n", e.what());
    }
    return 1;
}
