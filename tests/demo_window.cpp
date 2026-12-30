#include <windows.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <thread>

namespace {

void require(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

HWND waitForWindow(const PROCESS_INFORMATION& child)
{
    for (int i = 0; i < 200; ++i) {
        HWND window = nullptr;
        while ((window = FindWindowExW(nullptr, window, L"VitraGlassDemo", nullptr))) {
            DWORD pid{};
            GetWindowThreadProcessId(window, &pid);
            if (pid == child.dwProcessId && GetDlgItem(window, 103) && IsWindowVisible(window))
                return window;
        }
        require(WaitForSingleObject(child.hProcess, 50) == WAIT_TIMEOUT, "demo exited during startup");
    }
    throw std::runtime_error("demo window did not appear");
}

struct Panel {
    int pixels;
    POINT center;
};

// Request the child's own GDI client painting. This never copies the desktop.
Panel measure(HWND window)
{
    RECT r{};
    require(GetClientRect(window, &r) && r.right > 0 && r.bottom > 0, "empty client");
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), r.right, -r.bottom, 1, 32, BI_RGB};
    HDC dc = CreateCompatibleDC(nullptr);
    require(dc != nullptr, "CreateCompatibleDC failed");
    void* data{};
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &data, nullptr, 0);
    HGDIOBJ previous = bitmap ? SelectObject(dc, bitmap) : nullptr;
    const bool painted = previous && PrintWindow(window, dc, PW_CLIENTONLY) && GdiFlush();
    int count = 0;
    std::int64_t sumX = 0, sumY = 0;
    if (painted) {
        const auto* p = static_cast<const std::uint32_t*>(data);
        for (LONG y = 0; y < r.bottom; ++y)
            for (LONG x = 0; x < r.right; ++x)
                if ((*p++ & 0xffffff) == 0x192647) { // paintSolid fill, ignoring GDI alpha
                    ++count;
                    sumX += x;
                    sumY += y;
                }
    }
    if (previous) SelectObject(dc, previous);
    if (bitmap) DeleteObject(bitmap);
    DeleteDC(dc);
    require(painted && count > 5000, "solid panel missing from client paint");
    return {count, {LONG(sumX / count), LONG(sumY / count)}};
}

void exercise(HWND window)
{
    for (int id = 100; id <= 103; ++id)
        require(GetDlgItem(window, id) != nullptr, "missing control");
    const Panel first = measure(window);
    POINT p = first.center;
    SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(p.x, p.y));
    p.x += 32;
    SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(p.x, p.y));
    SendMessageW(window, WM_LBUTTONUP, 0, MAKELPARAM(p.x, p.y));
    const Panel moved = measure(window);
    require(std::abs(moved.center.x - p.x) <= 2 && std::abs(moved.center.y - p.y) <= 2,
            "drag did not translate panel");

    // The bottom-right grip should stretch the panel, not move it.
    const UINT dpi = GetDpiForWindow(window);
    const LONG gripX = p.x + MulDiv(220 - 30, dpi, 96);
    const LONG gripY = p.y + MulDiv(125 - 18, dpi, 96);
    SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(gripX, gripY));
    SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(gripX - 30, gripY - 25));
    SendMessageW(window, WM_LBUTTONUP, 0, MAKELPARAM(gripX - 30, gripY - 25));
    const Panel smaller = measure(window);
    require(smaller.pixels < moved.pixels && std::abs(smaller.center.x - p.x + 15) <= 2 &&
            std::abs(smaller.center.y - p.y + 12) <= 2, "corner drag did not resize panel");

    require(ClientToScreen(window, &p) != FALSE, "wheel coordinate conversion failed");
    SendMessageW(window, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), MAKELPARAM(p.x, p.y));
    require(measure(window).pixels > smaller.pixels * 1.05, "wheel did not enlarge panel");
    SendMessageW(GetDlgItem(window, 103), BM_CLICK, 0, 0);
    const Panel reset = measure(window);
    require(reset.pixels == first.pixels && reset.center.x == first.center.x &&
            reset.center.y == first.center.y, "reset did not restore panel");
}

void composition(HWND window)
{
    // Only a successful swap-chain present unhides this child. No screen capture.
    const auto surface = FindWindowExW(window, nullptr, L"VitraSurface", nullptr);
    require(surface != nullptr, "missing composition window");
    auto waitVisible = [&] {
        for (int i = 0; i < 200 && !IsWindowVisible(surface); ++i) Sleep(25);
        require(IsWindowVisible(surface) != FALSE, "no successful DirectComposition present");
    };
    waitVisible();
    std::puts("DirectComposition clear presented");
    SendMessageW(GetDlgItem(window, 102), BM_CLICK, 0, 0);
    require(!IsWindowVisible(surface), "solid did not hide the composition layer");
    SendMessageW(GetDlgItem(window, 101), BM_CLICK, 0, 0);
    waitVisible();
    std::puts("DirectComposition frost presented after solid");
}

} // namespace

int wmain(int argc, wchar_t** argv)
{
    if (argc != 3) return 2;
    const bool graphics = lstrcmpW(argv[2], L"composition") == 0;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    std::wstring command = L"\"" + std::wstring(argv[1]) + L"\"";
    if (!graphics) command += L" --solid";
    STARTUPINFOW startup{sizeof(STARTUPINFOW)};
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_SHOWNOACTIVATE;
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(argv[1], command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                        &startup, &child)) {
        std::fprintf(stderr, "CreateProcessW failed (%lu)\n", GetLastError());
        return 1;
    }
    CloseHandle(child.hThread);
    // PrintWindow and SendMessage are synchronous. Bound even a hung UI thread.
    std::thread watchdog([process = child.hProcess] {
        if (WaitForSingleObject(process, 25000) == WAIT_TIMEOUT) TerminateProcess(process, 1);
    });
    int result = 1;
    try {
        const auto window = waitForWindow(child);
        if (graphics) composition(window);
        else exercise(window);
        require(PostMessageW(window, WM_CLOSE, 0, 0) != FALSE, "WM_CLOSE failed");
        DWORD code{};
        require(WaitForSingleObject(child.hProcess, 5000) == WAIT_OBJECT_0 &&
                GetExitCodeProcess(child.hProcess, &code) && code == 0, "unclean demo exit");
        result = 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        TerminateProcess(child.hProcess, 1);
    }
    watchdog.join();
    CloseHandle(child.hProcess);
    return result;
}
