#include "clock.h"
#include <cstdio>
#include <fstream>
#include <stdexcept>

namespace {
using namespace vitra::clock_sample;
namespace fs = std::filesystem;

void require(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

void geometry()
{
    const Area a{HMONITOR(1), {-1920, -240, 0, 800}, 144};
    const Area b{HMONITOR(2), {-2000, -240, 0, 800}, 192};
    Placement state;
    require(state.move({-1915, 0, -1615, 200}, a).left == -1920, "work edge did not snap");
    require(state.move({-1910, 0, -1610, 200}, a).left == -1920, "snap lost hysteresis");
    require(state.move({-1910, 0, -1610, 200}, b).left == -1910, "snap leaked across screens");
    const auto fitA = fit({0, 800}, 100, a);
    require(fitA.right == 0 && fitA.bottom == 800 && fitA.left == -468, "negative work area or 150% size");
    const Area narrow{HMONITOR(3), {10, 50, 180, 130}, 192};
    const auto tiny = fit({250, 400}, 300, narrow);
    require(EqualRect(&tiny, &narrow.work), "entire window must remain on screen");
}

RECT bounds(HWND window)
{
    RECT r{};
    require(GetWindowRect(window, &r) && !IsRectEmpty(&r), "clock bounds");
    return r;
}

// Inspect the sample's own painted client in memory, without reading the desktop.
void render(HWND window)
{
    RECT r{};
    GetClientRect(window, &r);
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), r.right, -r.bottom, 1, 32, BI_RGB};
    void* bits{};
    auto dc = CreateCompatibleDC(nullptr);
    auto image = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    require(dc && image && bits, "render target unavailable");
    auto prior = SelectObject(dc, image);
    SendMessageW(window, WM_PRINTCLIENT, WPARAM(dc), PRF_CLIENT);
    GdiFlush();
    const auto* pixels = static_cast<const DWORD*>(bits);
    unsigned digits{}, date{};
    for (long y = 0; y < r.bottom; ++y)
        for (long x = 0; x < r.right; ++x)
            if (pixels[y * r.right + x] != pixels[0]) {
                if (y < r.bottom * 3 / 5) ++digits;
                else ++date;
            }
    SelectObject(dc, prior);
    DeleteObject(image);
    DeleteDC(dc);
    require(digits && date, "time or date not drawn");
    std::printf("Clock sample client=%ldx%ld time_pixels=%u date_pixels=%u\n", r.right, r.bottom, digits, date);
}

void exercise(const fs::path& root)
{
    Clock sample(root);
    const auto window = sample.open();
    require(window && !sample.ticking(), "hidden start");
    ShowWindow(window, SW_SHOWNOACTIVATE);
    UpdateWindow(window);
    require(IsWindowVisible(window) && sample.ticking(), "show did not schedule");
    render(window);
    const auto original = bounds(window);
    SendMessageW(window, WM_KEYDOWN, VK_RIGHT, 0);
    require(bounds(window).left > original.left, "keyboard move");
    SendMessageW(window, WM_KEYDOWN, VK_ADD, 0);
    const auto bigger = bounds(window);
    require(bigger.right - bigger.left > original.right - original.left, "keyboard resize");
    RECT client{};
    GetClientRect(window, &client);
    SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(client.right - 2, client.bottom - 2));
    SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(client.right + 30, client.bottom + 18));
    SendMessageW(window, WM_LBUTTONUP, 0, 0);
    const auto moved = bounds(window);
    require(moved.right > bigger.right && GetCapture() != window, "corner resize or capture release");
    ShowWindow(window, SW_HIDE);
    SendMessageW(window, WM_TIMER, 1, 0);
    SendMessageW(window, WM_TIMECHANGE, 0, 0);
    require(!sample.ticking(), "hidden timer revived");
    ShowWindow(window, SW_SHOWNOACTIVATE);
    require(sample.ticking(), "show did not restart");
    SendMessageW(window, WM_KEYDOWN, VK_ESCAPE, 0);
    require(sample.saved() && !IsWindow(window) && !sample.ticking(), "close did not save or stop");

    Clock reopened(root);
    const auto restored = reopened.open();
    const auto saved = bounds(restored);
    require(std::abs(saved.left - moved.left) <= 1 && std::abs(saved.top - moved.top) <= 1 &&
            std::abs(saved.right - moved.right) <= 1 && std::abs(saved.bottom - moved.bottom) <= 1,
            "saved size or position lost");
    const auto dir = root / L"VitraClockSample";
    const auto profile = dir / L"position.v1";
    const auto lock = CreateFileW(profile.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    require(lock != INVALID_HANDLE_VALUE, "cannot inject sharing failure");
    SendMessageW(restored, WM_CLOSE, 0, 0);
    CloseHandle(lock);
    require(!reopened.saved() && fs::file_size(profile) > 1, "failed replacement lost prior position");
    { std::ofstream(profile, std::ios::binary | std::ios::trunc) << 'x'; }
    Clock fallback(root);
    const auto fresh = fallback.open();
    const auto reset = bounds(fresh);
    require(EqualRect(&reset, &original), "truncated placement did not fall back");
    SendMessageW(fresh, WM_CLOSE, 0, 0);
    require(fallback.saved() && fs::remove(profile) && fs::remove(dir), "sample cleanup failed");
}
} // namespace

int main() try
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    geometry();
    const auto root = fs::current_path() / (L"clock-" + std::to_wstring(GetCurrentProcessId()));
    require(fs::create_directory(root), "test directory");
    exercise(root);
    require(fs::remove(root), "sample left temporary files");
    std::puts("Clock sample: DPI, snap, keyboard, corner resize, timer retirement, restart and failed save passed");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Clock sample failed: %s\n", e.what());
    return 1;
}
