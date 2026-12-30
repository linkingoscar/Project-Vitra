// WGC interop adapted from Atrium Desktop, native/core/render/capture.cpp.
// Copyright (c) 2026 wynter-yaxley and Atrium Desktop contributors.
// MIT license, see third-party/atrium/LICENSE.
#include "monitor.h"

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>

#include <atomic>
#include <optional>
#include <utility>
#ifdef VITRA_WGC_TEST_WINDOW
#include <cstdio>
#endif

namespace vitra {
namespace {
namespace capture = winrt::Windows::Graphics::Capture;
namespace directx = winrt::Windows::Graphics::DirectX;

// A late callback retains only its own signal, never the host or a recycled HANDLE.
struct Signal {
    winrt::handle ready;
    std::atomic<bool> active{true}, closed{false};

    Signal()
    {
        ready.attach(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        winrt::check_bool(ready.get());
    }

    void notify(bool ended) noexcept
    {
        if (!active.load()) return;
        if (ended) closed.store(true);
        SetEvent(ready.get());
    }
};

struct FrameLease {
    capture::Direct3D11CaptureFrame frame;
    ID3D11DeviceContext* context;

    void release()
    {
        context->Flush(); // Submit all copies while WGC still owns the checked-out surface.
        std::exchange(frame, nullptr).Close();
    }
    ~FrameLease()
    {
        if (frame) {
            try { release(); } catch (...) {} // Preserve the original consumer error.
        }
    }
};
} // namespace

struct MonitorCapture::State {
    std::shared_ptr<Signal> signal = std::make_shared<Signal>();
    winrt::com_ptr<ID3D11DeviceContext> context;
    directx::Direct3D11::IDirect3DDevice device{nullptr};
    capture::GraphicsCaptureItem item{nullptr};
    capture::Direct3D11CaptureFramePool pool{nullptr};
    capture::GraphicsCaptureSession session{nullptr};
    std::optional<winrt::event_token> arrived, closed;
    winrt::Windows::Graphics::SizeInt32 size{};

    ~State()
    {
        // Also runs if any step of session setup throws.
        signal->active.store(false);
        if (arrived) pool.FrameArrived(*arrived);
        if (closed) item.Closed(*closed);
        try { if (session) session.Close(); } catch (...) {}
        try { if (pool) pool.Close(); } catch (...) {}
    }
};

#ifdef VITRA_WGC_TEST_WINDOW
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
    std::puts("WGC: create item for owned window");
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
#ifdef VITRA_WGC_TEST_WINDOW
    std::puts("WGC: bind closed signal and wrap DXGI device");
#endif
    s.closed = s.item.Closed([signal = s.signal](auto&&, auto&&) noexcept { signal->notify(true); });
    s.size = s.item.Size();
    if (s.size.Width != width || s.size.Height != height) throw winrt::hresult_error(DXGI_ERROR_ACCESS_LOST);

    s.context = gpu.context;
    winrt::com_ptr<::IInspectable> projected;
    winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(gpu.device.as<IDXGIDevice>().get(), projected.put()));
    s.device = projected.as<directx::Direct3D11::IDirect3DDevice>();
#ifdef VITRA_WGC_TEST_WINDOW
    std::puts("WGC: initialize free-threaded frame pool");
#endif
    s.pool = capture::Direct3D11CaptureFramePool::CreateFreeThreaded(
        s.device, directx::DirectXPixelFormat::B8G8R8A8UIntNormalized, 1, s.size);
    s.arrived = s.pool.FrameArrived([signal = s.signal](auto&&, auto&&) noexcept { signal->notify(false); });
    s.session = s.pool.CreateCaptureSession(s.item);
#ifdef VITRA_WGC_TEST_WINDOW
    std::puts("WGC: disable cursor capture and start");
#endif
    s.session.IsCursorCaptureEnabled(false);
    // Keep the Windows capture indicator and never switch to a different capture API.
    if (lost()) throw winrt::hresult_error(DXGI_ERROR_ACCESS_LOST);
    if (WaitForSingleObject(cancel, 0) != WAIT_TIMEOUT) throw winrt::hresult_canceled();
    s.session.StartCapture();
#ifdef VITRA_WGC_TEST_WINDOW
    std::puts("WGC: awaiting frames");
#endif
}

MonitorCapture::~MonitorCapture() = default;

HANDLE MonitorCapture::event() const noexcept { return state->signal->ready.get(); }
bool MonitorCapture::lost() const noexcept { return state->signal->closed.load(); }

bool MonitorCapture::take(const std::function<void(ID3D11Texture2D*)>& consume)
{
    auto& s = *state;
    try {
        if (lost()) throw winrt::hresult_error(DXGI_ERROR_ACCESS_LOST);
        FrameLease lease{s.pool.TryGetNextFrame(), s.context.get()};
        if (!lease.frame) return false;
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
            consume(source.get());
        }
        lease.release();
        if (lost()) throw winrt::hresult_error(DXGI_ERROR_ACCESS_LOST);
        return true;
    } catch (...) {
        s.signal->closed.store(true);
        throw;
    }
}

} // namespace vitra
