// WGC integration test. The only source is our own unadorned red/blue HWND.
#include "last_frame.h"
#include "monitor.h"
#include "session_signal.h"
#include "i9/window_plan.h"
#include <dwmapi.h>
#include <chrono>
#include <fstream>

#include "material_apartment.h"
#include "desktop_apartment.h"
#include <cstdio>
#include <cwchar>
#include <thread>

namespace {
constexpr int width = 320, height = 180;
HWND extra{};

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
    const auto state = GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (message == WM_APP+1 && extra) {
        ShowWindow(extra, SW_SHOWMINNOACTIVE);
        ShowWindow(extra, SW_RESTORE);
        if (!SetWindowPos(extra, hwnd, 45, 60, 384, 216, SWP_NOACTIVATE)) return 0;
        InvalidateRect(extra, nullptr, FALSE);
        UpdateWindow(extra);
        return !IsIconic(extra) && SUCCEEDED(DwmFlush());
    }
    if (message == WM_APP) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, LONG_PTR(w));
        // Keep the historical full-window transition. In the multi-window
        // workload move text and then change only the central color block.
        RECT block{};
        GetClientRect(hwnd, &block);
        const auto cx = block.right/2, cy = block.bottom/2;
        const RECT text{0, 0, 180, 44}, center{cx-24, cy-24, cx+24, cy+24};
        InvalidateRect(hwnd, w <= 1 ? nullptr : (w & 1) ? &center : &text, FALSE);
        UpdateWindow(hwnd);
        return 0;
    }
    if (message == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        SetDCBrushColor(dc, state == 1 ? RGB(0, 0, 255) : RGB(255, 0, 0));
        FillRect(dc, &ps.rcPaint, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        if (state > 1) {
            TextOutW(dc, int(state & ~1)*4, 8, L"Vitra 03P", 9);
            if (state & 1) {
                RECT bounds{};
                GetClientRect(hwnd, &bounds);
                const auto cx = bounds.right/2, cy = bounds.bottom/2;
                const RECT block{cx-24, cy-24, cx+24, cy+24};
                SetDCBrushColor(dc, RGB(0, 0, 255));
                FillRect(dc, &block, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            }
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (message == WM_CLOSE) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, message, w, l);
}

void capture(HWND owned, HANDLE cancel, int w, int h, std::ostream* samples)
{
    const bool multi = samples != nullptr;
    using Clock = std::chrono::steady_clock;
    using Micros = std::chrono::duration<double, std::micro>;
    std::puts("WGC creating GPU and readback texture");
    auto gpu = atrium::Gpu::ForMonitor(MonitorFromWindow(owned, MONITOR_DEFAULTTONEAREST));
    const D3D11_TEXTURE2D_DESC desc{1, 1, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0},
                                    D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ};
    winrt::com_ptr<ID3D11Texture2D> pixel;
    winrt::check_hresult(gpu.device->CreateTexture2D(&desc, nullptr, pixel.put()));

    std::puts("WGC creating session for test window");
    if (multi) window_plan::fixtures(gpu);
    vitra::MonitorCapture source(gpu, owned, w, h, cancel);
    vitra::LastFrame cache, full;
    const VgArea frameArea{0, 0, w, h};
    const auto started = Clock::now();
    ULONGLONG lastComplete{};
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
        vitra::CopyResult update{};
        VgCopyPlan plan{};
        double copyUs{};
        unsigned count{};
        const auto notified = Clock::now();
        if (!source.take([&](ID3D11Texture2D* frame, const VgDamage& damage) {
            ++frames;
            if (damage.count) ++reports;
            // No metadata means a full copy, including on older Windows.
            coversCenter = !damage.count;
            for (uint32_t i = 0; i < damage.count; ++i) {
                const auto& r = damage.areas[i];
                coversCenter |= r.x <= w / 2 && r.y <= h / 2 &&
                                int64_t(r.x) + r.width > w / 2 && int64_t(r.y) + r.height > h / 2;
            }
            const auto now = GetTickCount64();
            count = damage.count;
            plan = vitra::framePlan(cache.get() != nullptr, now-lastComplete,
                                    frameArea, frameArea, frameArea, damage);
            if (!plan.valid) lastComplete = now;
            const auto start = Clock::now();
            update = cache.copy(gpu, frame, {}, plan);
            copyUs = Micros(Clock::now()-start).count();
            full.copy(gpu, frame);
            return true;
        })) continue;
        const auto timing = source.sample();
        const auto ready = Clock::now();
        winrt::check_bool(window_plan::read(gpu, cache.get()) == window_plan::read(gpu, full.get()));
        if (samples) {
            const char* reason = frames == 1 ? "seed" : !timing.enabled ? "disabled" :
                timing.arrivals != 1 ? "coalesced-or-missed" : !count ? "no-usable-report" :
                !plan.valid ? "refresh-or-invalid" : update.pixels < uint64_t(w)*h ? "partial" : "full-area";
            *samples << w << ',' << h << ',' << frames << ',' << timing.sdk << ',' << timing.enabled
                     << ',' << timing.arrivals << ',' << count << ',' << plan.valid << ',' << reason
                     << ',' << update.pixels*4 << ',' << update.redraw << ',' << timing.acquireUs
                     << ',' << copyUs << ',' << timing.flushUs << ',' << timing.releaseUs << ','
                     << Micros(ready-started).count() << ',' << Micros(ready-notified).count() << ",1\n";
        }
        std::printf("I91-WGC size=%dx%d frame=%u sdk=%d enabled=%d arrivals=%u regions=%u "
                    "valid=%u incremental=%d bytes=%llu redraw=%d acquire_us=%.2f copy_us=%.2f "
                    "flush_us=%.2f release_us=%.2f elapsed_us=%.2f take_us=%.2f parity=1\n",
                    w, h, frames, int(timing.sdk), int(timing.enabled), timing.arrivals, count, plan.valid,
                    int(update.pixels < uint64_t(w)*h), update.pixels*4, int(update.redraw),
                    timing.acquireUs, copyUs, timing.flushUs, timing.releaseUs,
                    Micros(ready-started).count(), Micros(ready-notified).count());

        // Read one pixel from the owned snapshot after the WGC frame has closed.
        const D3D11_BOX center{UINT(w/2), UINT(h/2), 0, UINT(w/2 + 1), UINT(h/2 + 1), 1};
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
        if (multi) {
            for (int i = 2; i <= 12; i += 2)
                winrt::check_bool(PostMessageW(owned, WM_APP, i, 0));
        }
        winrt::check_bool(PostMessageW(owned, WM_APP, multi ? 13 : 1, 0));
    }
    std::printf("WGC timeout waiting for %s, frames=%u reports=%u\n", blue ? "blue" : "red", frames, reports);
    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
}
} // namespace

int main(int argc, char** argv) try
{
    const bool multi = argc == 2 && std::strcmp(argv[1], "--multi") == 0;
    if (argc != 1 && !multi) return 2;
    i91_register_window_policy();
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
    if (multi) {
        extra = CreateWindowExW(WS_EX_APPWINDOW, wc.lpszClassName, L"Vitra pattern", WS_POPUP,
            40, 40, width, height, nullptr, nullptr, wc.hInstance, nullptr);
        if (!extra) return failure("Create second pattern");
        ShowWindow(extra, SW_SHOWNOACTIVATE);
        UpdateWindow(extra);
    }
    int result = 1;
    std::thread worker([&] {
        std::printf("WGC capture thread %lu\n", GetCurrentThreadId());
        try {
            vitra::MaterialApartment apartment;
            checkLateCallbacks();
            std::ofstream samples;
            if (multi) {
                samples.exceptions(std::ios::failbit | std::ios::badbit);
                samples.open("i91-wgc.csv");
                samples << "width,height,frame,sdk,enabled,arrivals,regions,valid,reason,bytes,redraw,"
                           "acquire_us,copy_us,flush_us,release_us,elapsed_us,take_us,parity\n";
            }
            capture(owned, cancel.get(), width, height, multi ? &samples : nullptr);
            if (multi) {
                // First source partly covered by the second. Reverse their order
                // and recreate at a new size, never switching to monitor capture.
                DWORD_PTR resized{};
                winrt::check_bool(SendMessageTimeoutW(owned, WM_APP+1, 0, 0,
                    SMTO_ABORTIFHUNG, 2000, &resized) && resized);
                capture(extra, cancel.get(), 384, 216, &samples);
                samples.close();
                std::puts("WGC second window rebuilt and verified");
            }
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
    if (extra && !DestroyWindow(extra)) return failure("destroy second pattern");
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
