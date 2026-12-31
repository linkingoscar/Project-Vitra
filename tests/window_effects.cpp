// Exercise only test-owned windows. No desktop capture or third-party HWNDs.
#include "window_effects.h"
#include "visuals.h"
#include "lume_dock_spring.h"

#include <dwmapi.h>
#include <uxtheme.h>
#include <cstdio>
#include <stdexcept>

namespace {
using namespace vitra::dock;

void require(bool value, const char* reason)
{
    if (!value) throw std::runtime_error(reason);
}

void geometry()
{
    const RECT from{-1200, -800, -440, -250};
    const RECT icons[]{{-850, -190, -800, -140}, {-1030, -940, -980, -890},
                       {-1350, -660, -1300, -610}, {-320, -260, -270, -210}};
    for (unsigned edge = 0; edge < 4; ++edge) {
        RECT extent{};
        UnionRect(&extent, &from, &icons[edge]);
        for (int step = 0; step <= 100; ++step) {
            const auto strips = genie::strips(from, icons[edge], edge, step * .01f);
            RECT unionBox{}, previous{};
            LONG first{}, last{}, covered{};
            for (const auto& r : strips) {
                if (IsRectEmpty(&r)) continue;
                RECT intersection{};
                require(IntersectRect(&intersection, &r, &extent) && EqualRect(&intersection, &r),
                        "flight escaped window bounds");
                require(!IntersectRect(&intersection, &previous, &r), "two strips overlap");
                previous = r;
                UnionRect(&unionBox, &unionBox, &r);
                last = edge < 2 ? r.right - r.left : r.bottom - r.top;
                if (!first) first = last;
                covered += (r.right - r.left) * (r.bottom - r.top);
            }
            if (!step) require(EqualRect(&unionBox, &from) && covered == 760 * 550, "first frame discontinuity");
            if (step == 30) require(first > last && last > 0, "icon-facing edge did not taper");
            if (step == 100) require(!covered, "last frame leaked pixels");
        }
    }
}

// Simulate four 400 ms flights at a 6.25 ms frame interval. Only CPU
// geometry and building the real Win32 region are timed, not DWM or a GPU.
void motion4k()
{
    using lume::platform::windows::AnimationSeconds;
    constexpr int frames = int(genie::flightSeconds * 160);
    const RECT from{-3840, -2160, 0, 0};
    const RECT icons[]{{-402, -118, -310, -26}, {-3450, -2134, -3358, -2042},
                       {-3822, -820, -3730, -728}, {-114, -1870, -22, -1778}};
    std::array<double, frames * 4> costs{};
    int commands{}, samples{}, skipped{};
    const int smallSlices = genie::sliceCount({0, 0, 480, 300}, 0);
    require(smallSlices >= 12 && smallSlices < 32, "small window over-allocated thumbnails");
    for (unsigned edge = 0; edge < 4; ++edge) {
        const int slices = genie::sliceCount(from, edge);
        require(slices == genie::rows, "4K flight lost mesh detail");
        genie::Strips previous{};
        for (int step = 0; step < frames; ++step) {
            const double begin = AnimationSeconds();
            const auto strips = genie::strips(from, icons[edge], edge, float(step) / frames, slices);
            const auto mask = genie::silhouette(strips, edge);
            costs[samples++] = (AnimationSeconds() - begin) * 1000;
            RECT bbox{}, expected{};
            for (int i = 0; i < slices; ++i) {
                const auto& box = strips[i];
                if (EqualRect(&box, &previous[i])) ++skipped;
                else ++commands;
                if (IsRectEmpty(&box)) continue;
                require(mask && PtInRegion(mask, box.left, box.top) &&
                        PtInRegion(mask, box.right - 1, box.bottom - 1), "region clipped a 4K slice");
                UnionRect(&expected, &expected, &box);
            }
            if (mask) {
                require(GetRgnBox(mask, &bbox) != ERROR && EqualRect(&bbox, &expected), "incorrect region bounds");
                DeleteObject(mask);
            } else require(IsRectEmpty(&expected), "missing 4K region");
            if (step && step < frames * 3 / 4)
                require(!IsRectEmpty(&expected), "4K flight terminated early");
            previous = strips;
        }
    }
    require(samples == 256 && skipped > samples && commands > 0, "no reusable slices");
    std::sort(costs.begin(), costs.end());
    std::printf("Genie 4K 160Hz simulation: %d samples, CPU geometry+region P95 %.4f ms, "
                "dirty slices %d, unchanged %d, small-window slices %d\n",
                samples, costs[(samples * 95 + 99) / 100 - 1], commands, skipped, smallSlices);
}

unsigned minimized{};
LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_SYSCOMMAND && w == SC_MINIMIZE) {
        ++minimized;
        ShowWindow(h, SW_SHOWMINNOACTIVE);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

struct Fixture {
    HWND window{};
    ~Fixture() { if (window) DestroyWindow(window); }
};

void windows()
{
    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    wc.lpszClassName = L"VitraEffectFixture";
    require(RegisterClassW(&wc) != 0, "register window class");
    Fixture dock{CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_LAYERED, wc.lpszClassName, L"Panel", WS_POPUP,
                                 80, 430, 270, 80, nullptr, nullptr, wc.hInstance, nullptr)};
    Fixture app{CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"Preview", WS_OVERLAPPEDWINDOW,
                                90, 80, 350, 260, nullptr, nullptr, wc.hInstance, nullptr)};
    const auto input = dock.window, target = app.window;
    require(input && target && SetLayeredWindowAttributes(input, 0, 255, LWA_ALPHA), "create fixtures");
    ShowWindow(input, SW_SHOWNOACTIVATE);
    ShowWindow(target, SW_SHOWNOACTIVATE);
    UpdateWindow(target);
    const IconSource source{16, 77, target, GetCurrentProcessId()};
    const RECT tile{120, 450, 160, 490};
    auto stale = source;
    ++stale.pid;
    WindowEffects effect;
    require(!effect.preview(input, {stale}, tile, 0, 1) &&
            !effect.minimize(input, stale, tile, 0, 1) && !effect.active(), "accepted a stale process ID");

    HTHUMBNAIL test{};
    DWORD affinity{}, cloaked{};
    if (!SetWindowDisplayAffinity(input, WDA_EXCLUDEFROMCAPTURE) ||
        !GetWindowDisplayAffinity(input, &affinity) || affinity != WDA_EXCLUDEFROMCAPTURE ||
        FAILED(DwmGetWindowAttribute(target, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) || cloaked ||
        FAILED(DwmRegisterThumbnail(input, target, &test))) {
        std::puts("DWM thumbnail or exclusion unavailable on this runner; geometry and rejection paths passed");
        return;
    }
    DwmUnregisterThumbnail(test);
    require(effect.preview(input, {stale, source, source}, tile, 0, 1) && effect.active(), "thumbnail failed");
    const auto findPopup = [&] {
        HWND candidate{};
        while ((candidate = FindWindowExW(nullptr, candidate, L"VitraWindowEffects", nullptr))) {
            if (GetWindowThreadProcessId(candidate, nullptr) == GetCurrentThreadId() &&
                GetWindow(candidate, GW_OWNER) == input) break;
        }
        return candidate;
    };
    const auto popup = findPopup();
    require(popup && GetWindowDisplayAffinity(popup, &affinity) && affinity == WDA_EXCLUDEFROMCAPTURE,
            "preview leaked a non-excluded surface");
    require(effect.previewing() && effect.animating(), "preview missing entry animation");
    SendMessageW(popup, WM_MOUSEMOVE, 0, MAKELPARAM(35, 35));
    UpdateWindow(popup);
    Sleep(145);
    effect.tick();
    BYTE alpha{};
    require(effect.previewing() && !effect.animating() && GetLayeredWindowAttributes(popup, nullptr, &alpha, nullptr) &&
            alpha == 255, "preview did not settle or stop animating");
    SendMessageW(popup, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(35, 35));
    SendMessageW(popup, WM_CANCELMODE, 0, 0);
    SendMessageW(popup, WM_LBUTTONUP, 0, MAKELPARAM(35, 35));
    require(!effect.consumeSelection(source.token), "canceled click activated a window");
    require(!effect.consumeSelection(source.token), "accepted an unsolicited window token");
    SendMessageW(popup, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(35, 35));
    SendMessageW(popup, WM_LBUTTONUP, 0, MAKELPARAM(35, 35));
    effect.tick(); // A watchdog message was already ahead of the posted click.
    MSG msg{};
    require(PeekMessageW(&msg, input, WindowEffects::selected, WindowEffects::selected, PM_REMOVE) &&
            msg.wParam == source.token, "preview lost the validated activation token");
    require(!effect.consumeSelection(source.token + 1) && effect.consumeSelection(msg.wParam) &&
            !effect.consumeSelection(msg.wParam), "mismatched or repeated selection accepted");
    require(!effect.active() && !IsWindow(popup), "selected preview was not released");
    const auto clickDuringEntry = [&] {
        require(effect.preview(input, {source}, tile, 0, 1) && effect.animating(), "animate next preview");
        const auto current = findPopup();
        require(current != nullptr, "missing new preview");
        SendMessageW(current, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(35, 35));
        SendMessageW(current, WM_LBUTTONUP, 0, MAKELPARAM(35, 35));
        effect.tick(); // A previously scheduled animation frame wins the race.
        require(effect.active() && !effect.animating() &&
                PeekMessageW(&msg, input, WindowEffects::selected, WindowEffects::selected, PM_REMOVE) &&
                msg.wParam == source.token, "frame dropped the pending click");
        return msg.wParam;
    };
    const auto early = clickDuringEntry();
    require(effect.consumeSelection(early) && !effect.active(), "entry click was not consumed");
    const auto expired = clickDuringEntry();
    Sleep(290);
    require(!effect.consumeSelection(expired), "expired click accepted before watchdog");
    effect.tick();
    require(!effect.active(), "expired click retained a thumbnail");
    const auto handles = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    for (int n = 0; n < 12; ++n) {
        require(effect.preview(input, {source}, tile, 0, 1, true) && effect.previewing() && !effect.animating(),
                "reduced motion opened a moving preview");
        effect.close();
    }
    require(GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS) <= handles + 3, "preview leaked GDI objects");
    const auto hidden = clickDuringEntry();
    ShowWindow(target, SW_HIDE);
    require(!effect.consumeSelection(hidden), "hidden source accepted a pending click");
    effect.tick();
    require(!effect.active(), "hidden source retained a preview");
    ShowWindow(target, SW_SHOWNOACTIVATE);
    require(effect.minimize(input, source, tile, 0, 1), "minimize failed");
    require(PeekMessageW(&msg, target, WM_SYSCOMMAND, WM_SYSCOMMAND, PM_REMOVE), "missing minimize command");
    DispatchMessageW(&msg);
    require(minimized == 1 && IsIconic(target), "command did not minimize the test window");
    effect.tick();
    ShowWindow(target, SW_RESTORE);
    effect.tick();
    require(!effect.active() && minimized == 1, "restore did not cancel the flight");
    std::puts("DWM thumbnail, stale identities, activation, minimize and restore passed");
}
}

int main()
{
    Gdiplus::GdiplusStartupInput options;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token, &options, nullptr) != Gdiplus::Ok) return 1;
    BufferedPaintInit();
    int result{};
    try {
        geometry();
        motion4k();
        windows();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Dock effects: %s\n", error.what());
        result = 1;
    }
    BufferedPaintUnInit();
    Gdiplus::GdiplusShutdown(token);
    return result;
}
