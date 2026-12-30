// WGC integration test. The only source is our own unadorned red/blue HWND.
#include "last_frame.h"
#include "monitor.h"

#include <roapi.h>
#include <cstdio>
#include <thread>

namespace {
constexpr int width = 320, height = 180;

LRESULT CALLBACK paint(HWND hwnd, UINT message, WPARAM w, LPARAM l)
{
    static COLORREF color = RGB(255, 0, 0);
    if (message == WM_APP) {
        color = RGB(0, 0, 255);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    if (message == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        SetDCBrushColor(dc, color);
        FillRect(dc, &ps.rcPaint, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (message == WM_CLOSE) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, message, w, l);
}

void capture(HWND owned, HANDLE cancel)
{
    atrium::Gpu gpu;
    winrt::check_hresult(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
        gpu.device.put(), nullptr, gpu.context.put()));
    gpu.device.as<ID3D11Multithread>()->SetMultithreadProtected(TRUE);
    const D3D11_TEXTURE2D_DESC desc{1, 1, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0},
                                    D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ};
    winrt::com_ptr<ID3D11Texture2D> pixel;
    winrt::check_hresult(gpu.device->CreateTexture2D(&desc, nullptr, pixel.put()));

    vitra::MonitorCapture source(gpu, owned, width, height, cancel);
    vitra::LastFrame cache;
    const HANDLE signals[]{cancel, source.event()};
    const ULONGLONG until = GetTickCount64() + 12000;
    bool blue = false;
    while (GetTickCount64() < until) {
        DWORD signaled = WaitForMultipleObjects(2, signals, FALSE, 250);
        if (signaled == WAIT_TIMEOUT) continue;
        if (signaled != WAIT_OBJECT_0 + 1) throw winrt::hresult_error(E_ABORT);
        if (!source.take([&](ID3D11Texture2D* frame) { cache.copy(gpu, frame); })) continue;

        // Read one pixel from the owned snapshot after the WGC frame has closed.
        constexpr D3D11_BOX center{width / 2, height / 2, 0, width / 2 + 1, height / 2 + 1, 1};
        gpu.context->CopySubresourceRegion(pixel.get(), 0, 0, 0, 0, cache.get(), 0, &center);
        D3D11_MAPPED_SUBRESOURCE map{};
        winrt::check_hresult(gpu.context->Map(pixel.get(), 0, D3D11_MAP_READ, 0, &map));
        const auto* p = static_cast<const BYTE*>(map.pData);
        const bool expected = p[blue ? 0 : 2] > 220 && p[blue ? 2 : 0] < 35 && p[1] < 35;
        gpu.context->Unmap(pixel.get(), 0);
        if (!expected) continue;
        if (blue) return;
        blue = true;
        winrt::check_bool(PostMessageW(owned, WM_APP, 0, 0));
    }
    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
}
} // namespace

int main()
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    winrt::handle cancel{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = paint;
    wc.lpszClassName = L"VitraWgcTest";
    if (!cancel || !RegisterClassW(&wc)) return 1;
    HWND owned = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP,
        20, 20, width, height, nullptr, nullptr, wc.hInstance, nullptr);
    if (!owned) return 1;
    ShowWindow(owned, SW_SHOWNOACTIVATE);
    UpdateWindow(owned);
    int result = 1;
    std::thread worker([&] {
        const HRESULT hr = RoInitialize(RO_INIT_MULTITHREADED);
        try {
            winrt::check_hresult(hr);
            capture(owned, cancel.get());
            std::puts("WGC window passed");
            result = 0;
        } catch (...) {
            std::printf("WGC window failed HRESULT 0x%08X\n", static_cast<unsigned>(winrt::to_hresult()));
        }
        if (SUCCEEDED(hr)) RoUninitialize();
        PostMessageW(owned, WM_CLOSE, 0, 0);
    });
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
    SetEvent(cancel.get());
    worker.join();
    DestroyWindow(owned);
    winrt::uninit_apartment();
    return result;
}
