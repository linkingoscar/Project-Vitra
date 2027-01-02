// WGC interop adapted from Atrium Desktop, native/core/render/capture.cpp.
// Copyright (c) 2026 wynter-yaxley and Atrium Desktop contributors.
// MIT license, see third-party/atrium/LICENSE.
#include "monitor.h"
#include "copy_plan.h"
#include "session_signal.h"

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#ifdef VITRA_WGC_DAMAGE
#include <winrt/Windows.Foundation.Metadata.h>
#endif
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>

#include <optional>
#ifdef VITRA_WGC_TEST_WINDOW
#include <chrono>
#endif
#include <utility>

namespace vitra {
namespace {
namespace capture = winrt::Windows::Graphics::Capture;
namespace directx = winrt::Windows::Graphics::DirectX;
#ifdef VITRA_WGC_TEST_WINDOW
using Clock = std::chrono::steady_clock;
using Micros = std::chrono::duration<double, std::micro>;
#endif

struct FrameLease {
    capture::Direct3D11CaptureFrame frame;
    ID3D11DeviceContext* context;
#ifdef VITRA_WGC_TEST_WINDOW
    MonitorCapture::Sample* sample{};
#endif

    void release(bool submitted = true)
    {
#ifdef VITRA_WGC_TEST_WINDOW
        const auto start = Clock::now();
#endif
        if (submitted) context->Flush(); // Submit copies before returning the borrowed surface.
#ifdef VITRA_WGC_TEST_WINDOW
        const auto flushed = Clock::now();
#endif
        std::exchange(frame, nullptr).Close();
#ifdef VITRA_WGC_TEST_WINDOW
        if (sample) {
            sample->flushUs = submitted ? Micros(flushed-start).count() : 0;
            sample->releaseUs = Micros(Clock::now()-flushed).count();
        }
#endif
    }
    ~FrameLease()
    {
        if (frame) {
            try { release(); } catch (...) {} // Preserve the original consumer error.
        }
    }
};

// Keep the frame complete: a missing/ambiguous report must always be safe to
// ignore. Older Windows builds and SDKs simply use the complete strip.
struct Reports {
    bool enabled{};

    void enable(const capture::GraphicsCaptureSession& session)
    {
#ifdef VITRA_WGC_DAMAGE
        try {
            using winrt::Windows::Foundation::Metadata::ApiInformation;
            constexpr auto frame = L"Windows.Graphics.Capture.Direct3D11CaptureFrame";
            if (!ApiInformation::IsPropertyPresent(L"Windows.Graphics.Capture.GraphicsCaptureSession", L"DirtyRegionMode") ||
                !ApiInformation::IsPropertyPresent(frame, L"DirtyRegionMode") ||
                !ApiInformation::IsPropertyPresent(frame, L"DirtyRegions")) return;
            session.DirtyRegionMode(capture::GraphicsCaptureDirtyRegionMode::ReportOnly);
            enabled = true;
        } catch (const winrt::hresult_error&) {}
#else
        (void)session;
#endif
    }

    VgDamage read(const capture::Direct3D11CaptureFrame& frame, unsigned arrivals)
    {
#ifdef VITRA_WGC_DAMAGE
        if (!singleReport(enabled, arrivals)) return {};
        try {
            if (frame.DirtyRegionMode() != capture::GraphicsCaptureDirtyRegionMode::ReportOnly)
                throw winrt::hresult_error(DXGI_ERROR_ACCESS_LOST);
        } catch (const winrt::hresult_no_interface&) {
            enabled = false;
            return {};
        }
        try {
            const auto regions = frame.DirtyRegions();
            if (!regions) return {};
            VgDamage result{};
            result.count = regions.Size();
            if (result.count > VG_DAMAGE_LIMIT) return {};
            for (uint32_t i = 0; i < result.count; ++i) {
                const auto r = regions.GetAt(i);
                result.areas[i] = {r.X, r.Y, r.Width, r.Height};
            }
            return result;
        } catch (const winrt::hresult_error&) {
            enabled = false;
        }
#else
        (void)frame;
        (void)arrivals;
#endif
        return {};
    }
};
} // namespace

struct MonitorCapture::State {
    std::shared_ptr<SessionSignal> signal = std::make_shared<SessionSignal>();
    winrt::com_ptr<ID3D11DeviceContext> context;
    directx::Direct3D11::IDirect3DDevice device{nullptr};
    capture::GraphicsCaptureItem item{nullptr};
    capture::Direct3D11CaptureFramePool pool{nullptr};
    capture::GraphicsCaptureSession session{nullptr};
    Reports reports;
#ifdef VITRA_WGC_TEST_WINDOW
    Sample sample{};
#endif
    std::optional<winrt::event_token> arrived, closed;
    winrt::Windows::Graphics::SizeInt32 size{};

    ~State()
    {
        // Also runs if any step of session setup throws.
        signal->retire();
        if (arrived) pool.FrameArrived(*arrived);
        if (closed) item.Closed(*closed);
        try { if (session) session.Close(); } catch (...) {}
        try { if (pool) pool.Close(); } catch (...) {}
    }
};

#ifdef VITRA_WGC_TEST_WINDOW
MonitorCapture::Sample MonitorCapture::sample() const noexcept { return state->sample; }

MonitorCapture::MonitorCapture(const atrium::Gpu& gpu, HWND ownedTestWindow, int width, int height, HANDLE cancel)
#else
MonitorCapture::MonitorCapture(const atrium::Gpu& gpu, HMONITOR monitor, int width, int height, HANDLE cancel)
#endif
    : state(std::make_unique<State>())
{
    if (!cancel || width <= 0 || height <= 0 || !gpu.device || !gpu.context)
        throw winrt::hresult_invalid_argument();
    if (!capture::GraphicsCaptureSession::IsSupported()) throw winrt::hresult_error(E_NOTIMPL);

    auto& s = *state;
    const auto factory = winrt::get_activation_factory<capture::GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
#ifdef VITRA_WGC_TEST_WINDOW
    // CI can exercise the frame pool on its own generated test pattern only.
    DWORD pid{};
    if (!ownedTestWindow || !GetWindowThreadProcessId(ownedTestWindow, &pid) || pid != GetCurrentProcessId())
        throw winrt::hresult_access_denied();
    winrt::check_hresult(factory->CreateForWindow(ownedTestWindow, winrt::guid_of<capture::GraphicsCaptureItem>(),
                                                 winrt::put_abi(s.item)));
#else
    if (!monitor) throw winrt::hresult_invalid_argument();
    winrt::check_hresult(factory->CreateForMonitor(monitor, winrt::guid_of<capture::GraphicsCaptureItem>(),
                                                  winrt::put_abi(s.item)));
#endif
    if (!s.item) throw winrt::hresult_error(E_FAIL);
    s.closed = s.item.Closed(SessionSignal::callback(s.signal, true));
    s.size = s.item.Size();
    if (s.size.Width != width || s.size.Height != height) throw winrt::hresult_error(DXGI_ERROR_ACCESS_LOST);

    s.context = gpu.context;
    winrt::com_ptr<::IInspectable> projected;
    winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(gpu.device.as<IDXGIDevice>().get(), projected.put()));
    s.device = projected.as<directx::Direct3D11::IDirect3DDevice>();
    s.pool = capture::Direct3D11CaptureFramePool::CreateFreeThreaded(
        s.device, directx::DirectXPixelFormat::B8G8R8A8UIntNormalized, 1, s.size);
    s.arrived = s.pool.FrameArrived(SessionSignal::callback(s.signal, false));
    s.session = s.pool.CreateCaptureSession(s.item);
    s.session.IsCursorCaptureEnabled(false);
    s.reports.enable(s.session);
    // Keep the Windows capture indicator and never switch to a different capture API.
    if (lost()) throw winrt::hresult_error(DXGI_ERROR_ACCESS_LOST);
    if (WaitForSingleObject(cancel, 0) != WAIT_TIMEOUT) throw winrt::hresult_canceled();
    s.session.StartCapture();
}

MonitorCapture::~MonitorCapture() = default;

HANDLE MonitorCapture::event() const noexcept { return state->signal->event(); }
bool MonitorCapture::lost() const noexcept { return state->signal->lost(); }

bool MonitorCapture::take(const Consumer& consume)
{
    auto& s = *state;
    try {
        if (lost()) throw winrt::hresult_error(DXGI_ERROR_ACCESS_LOST);
        const auto arrivals = s.signal->takeArrivals();
#ifdef VITRA_WGC_TEST_WINDOW
        const auto start = Clock::now();
#endif
        FrameLease lease{s.pool.TryGetNextFrame(), s.context.get()};
        if (!lease.frame) return false;
        bool copied{};
        {
            const auto size = lease.frame.ContentSize();
            if (size.Width != s.size.Width || size.Height != s.size.Height)
                throw winrt::hresult_error(DXGI_ERROR_ACCESS_LOST);
            using Access = ::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess;
            auto access = lease.frame.Surface().as<Access>();
            winrt::com_ptr<ID3D11Texture2D> source;
            winrt::check_hresult(access->GetInterface(IID_PPV_ARGS(source.put())));
            D3D11_TEXTURE2D_DESC desc{};
            source->GetDesc(&desc);
            if (lost() || desc.Width != UINT(size.Width) || desc.Height != UINT(size.Height) ||
                desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM || desc.SampleDesc.Count != 1 ||
                desc.MipLevels != 1 || desc.ArraySize != 1)
                throw winrt::hresult_error(DXGI_ERROR_ACCESS_LOST);
            const auto damage = s.reports.read(lease.frame, arrivals);
#ifdef VITRA_WGC_TEST_WINDOW
            lease.sample = &s.sample;
            s.sample = {};
#ifdef VITRA_WGC_DAMAGE
            s.sample.sdk = true;
#endif
            s.sample.enabled = s.reports.enabled;
            s.sample.arrivals = arrivals;
            s.sample.acquireUs = Micros(Clock::now()-start).count();
#endif
            copied = consume(source.get(), damage);
        }
        lease.release(copied);
        if (lost()) throw winrt::hresult_error(DXGI_ERROR_ACCESS_LOST);
        return true;
    } catch (...) {
        s.signal->fail();
        throw;
    }
}

} // namespace vitra
