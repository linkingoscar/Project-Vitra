// WGC integration test. The only source is our own unadorned red/blue HWND.
#include "last_frame.h"
#include "monitor.h"
#include "session_signal.h"

#include "material_apartment.h"
#include "desktop_apartment.h"
#include <cstdio>
#include <cwchar>
#include <thread>

namespace {
constexpr int width = 320, height = 180;

// The hosted runner may not write a Windows Error Reporting event. Record
// module offsets only, then let the OS terminate the failing test normally.
void location(void* pc)
{
    HMODULE module{};
    wchar_t file[MAX_PATH]{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(pc), &module) ||
        !GetModuleFileNameW(module, file, MAX_PATH)) return;
    const auto leaf = std::wcsrchr(file, L'\\');
    std::printf("WGC location %ls+0x%llx\n", leaf ? leaf + 1 : file,
                reinterpret_cast<UINT_PTR>(pc) - reinterpret_cast<UINT_PTR>(module));
}

LONG WINAPI reportFailure(EXCEPTION_POINTERS* info)
{
    std::printf("WGC fault on thread %lu code 0x%08lX\n", GetCurrentThreadId(),
                info->ExceptionRecord->ExceptionCode);
    location(info->ExceptionRecord->ExceptionAddress);
    void* stack[24]{};
    const auto frames = CaptureStackBackTrace(0, 24, stack, nullptr);
    for (USHORT i = 0; i < frames; ++i) location(stack[i]);
    return EXCEPTION_CONTINUE_SEARCH;
}

int failure(const char* operation)
{
    const auto code = GetLastError();
    std::printf("WGC %s failed Win32=0x%08lX\n", operation, code);
    return 1;
}

void checkLateCallbacks()
{
    using vitra::SessionSignal;
    auto old = std::make_shared<SessionSignal>();
    std::weak_ptr<SessionSignal> lifetime = old;
    {
        auto frame = SessionSignal::callback(old, false);
        auto closed = SessionSignal::callback(old, true);
        frame(nullptr, nullptr);
        winrt::check_bool(WaitForSingleObject(old->event(), 0) == WAIT_OBJECT_0 && !old->lost());
        winrt::check_bool(old->takeArrivals() == 1);
        frame(nullptr, nullptr);
        frame(nullptr, nullptr);
        winrt::check_bool(WaitForSingleObject(old->event(), 0) == WAIT_OBJECT_0 &&
                          old->takeArrivals() == 2 && !old->takeArrivals());
        old->retire();
        old.reset();
        auto current = std::make_shared<SessionSignal>();
        // WGC delivers both events after teardown and registration of the new session.
        frame(nullptr, nullptr);
        closed(nullptr, nullptr);
        auto retired = lifetime.lock();
        winrt::check_bool(retired && !retired->lost() && WaitForSingleObject(retired->event(), 0) == WAIT_TIMEOUT);
        winrt::check_bool(!current->lost() && WaitForSingleObject(current->event(), 0) == WAIT_TIMEOUT);
        SessionSignal::callback(current, true)(nullptr, nullptr);
        winrt::check_bool(current->lost() && WaitForSingleObject(current->event(), 0) == WAIT_OBJECT_0);
    }
    winrt::check_bool(lifetime.expired());
    std::puts("WGC retired callbacks isolated and released");
}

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
    std::puts("WGC creating GPU and readback texture");
    auto gpu = atrium::Gpu::ForMonitor(MonitorFromWindow(owned, MONITOR_DEFAULTTONEAREST));
    const D3D11_TEXTURE2D_DESC desc{1, 1, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0},
                                    D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ};
    winrt::com_ptr<ID3D11Texture2D> pixel;
    winrt::check_hresult(gpu.device->CreateTexture2D(&desc, nullptr, pixel.put()));

    std::puts("WGC creating session for test window");
    vitra::MonitorCapture source(gpu, owned, width, height, cancel);
    vitra::LastFrame cache;
    const HANDLE signals[]{cancel, source.event()};
    const ULONGLONG until = GetTickCount64() + 12000;
    bool blue = false;
    unsigned reports{}, frames{};
    std::puts("WGC session started, waiting for red");
    while (GetTickCount64() < until) {
        DWORD signaled = WaitForMultipleObjects(2, signals, FALSE, 250);
        if (signaled == WAIT_TIMEOUT) continue;
        if (signaled == WAIT_FAILED) winrt::throw_last_error();
        if (signaled != WAIT_OBJECT_0 + 1) throw winrt::hresult_error(E_ABORT);
        bool coversCenter = false;
        if (!source.take([&](ID3D11Texture2D* frame, const VgDamage& damage) {
            ++frames;
            if (damage.count) ++reports;
            // No metadata means a full copy, including on older Windows.
            coversCenter = !damage.count;
            for (uint32_t i = 0; i < damage.count; ++i) {
                const auto& r = damage.areas[i];
                coversCenter |= r.x <= width / 2 && r.y <= height / 2 &&
                                int64_t(r.x) + r.width > width / 2 && int64_t(r.y) + r.height > height / 2;
            }
            cache.copy(gpu, frame);
            return true;
        })) continue;

        // Read one pixel from the owned snapshot after the WGC frame has closed.
        constexpr D3D11_BOX center{width / 2, height / 2, 0, width / 2 + 1, height / 2 + 1, 1};
        gpu.context->CopySubresourceRegion(pixel.get(), 0, 0, 0, 0, cache.get(), 0, &center);
        D3D11_MAPPED_SUBRESOURCE map{};
        winrt::check_hresult(gpu.context->Map(pixel.get(), 0, D3D11_MAP_READ, 0, &map));
        const auto* p = static_cast<const BYTE*>(map.pData);
        const bool expected = p[blue ? 0 : 2] > 220 && p[blue ? 2 : 0] < 35 && p[1] < 35;
        gpu.context->Unmap(pixel.get(), 0);
        if (!expected) continue;
        if (blue) {
            std::printf("WGC damage reports=%u frames=%u center covered=%d\n", reports, frames, int(coversCenter));
            winrt::check_bool(coversCenter);
            std::puts("WGC blue verified, revoking events and releasing session and GPU");
            return;
        }
        std::puts("WGC red verified, requesting blue");
        blue = true;
        winrt::check_bool(PostMessageW(owned, WM_APP, 0, 0));
    }
    std::printf("WGC timeout waiting for %s, frames=%u reports=%u\n", blue ? "blue" : "red", frames, reports);
    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
}
} // namespace

int main() try
{
    // CTest redirects stdout. Keep the final completed stage even if a
    // driver or provider terminates the process before normal CRT cleanup.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    SetUnhandledExceptionFilter(reportFailure);
    std::printf("WGC initializing test window on UI thread %lu\n", GetCurrentThreadId());
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    // Match runDesktop. The UI owns a Win32 window, only the capture
    // worker needs a Windows Runtime apartment and activation factories.
    vitra::DesktopApartment desktop;
    winrt::check_hresult(desktop.start());
    winrt::handle cancel{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    if (!cancel) return failure("CreateEventW");
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = paint;
    wc.lpszClassName = L"VitraWgcTest";
    if (!RegisterClassW(&wc)) return failure("RegisterClassW");
    HWND owned = CreateWindowExW(WS_EX_APPWINDOW, wc.lpszClassName, L"Vitra WGC test", WS_POPUP,
        20, 20, width, height, nullptr, nullptr, wc.hInstance, nullptr);
    if (!owned) return failure("CreateWindowExW");
    ShowWindow(owned, SW_SHOWNORMAL);
    UpdateWindow(owned);
    int result = 1;
    std::thread worker([&] {
        std::printf("WGC capture thread %lu\n", GetCurrentThreadId());
        try {
            vitra::MaterialApartment apartment;
            checkLateCallbacks();
            capture(owned, cancel.get());
            std::puts("WGC capture resources released");
            result = 0;
        } catch (const winrt::hresult_error& error) {
            std::printf("WGC window HRESULT 0x%08X: %ls\n", static_cast<unsigned>(error.code()), error.message().c_str());
        } catch (...) {
            std::printf("WGC window failed HRESULT 0x%08X\n", static_cast<unsigned>(winrt::to_hresult()));
        }
        std::printf("WGC worker exit=%d\n", result);
        if (!PostMessageW(owned, WM_CLOSE, 0, 0)) failure("PostMessageW(WM_CLOSE)");
    });
    MSG msg{};
    int message{};
    while ((message = GetMessageW(&msg, nullptr, 0, 0)) > 0) DispatchMessageW(&msg);
    if (message < 0) failure("GetMessageW");
    std::puts("WGC test window message loop finished");
    SetEvent(cancel.get());
    worker.join();
    std::puts("WGC worker joined");
    if (!DestroyWindow(owned)) return failure("DestroyWindow");
    std::puts("WGC test window destroyed");
    winrt::check_hresult(desktop.close());
    std::puts("WGC UI apartment released");
    if (message < 0) return 1;
    if (!result) std::puts("WGC window passed");
    return result;
} catch (...) {
    std::printf("WGC main failed HRESULT 0x%08X\n", static_cast<unsigned>(winrt::to_hresult()));
    return 1;
}
