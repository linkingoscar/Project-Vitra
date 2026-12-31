// Exercise only test-owned windows. No desktop capture or third-party HWNDs.
#include "window_effects.h"

#include <dwmapi.h>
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
    HWND popup{};
    while ((popup = FindWindowExW(nullptr, popup, L"VitraWindowEffects", nullptr))) {
        if (GetWindowThreadProcessId(popup, nullptr) == GetCurrentThreadId() && GetWindow(popup, GW_OWNER) == input)
            break;
    }
    require(popup && GetWindowDisplayAffinity(popup, &affinity) && affinity == WDA_EXCLUDEFROMCAPTURE,
            "preview leaked a non-excluded surface");
    require(!effect.consumeSelection(source.token), "accepted an unsolicited window token");
    SendMessageW(popup, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(35, 35));
    SendMessageW(popup, WM_LBUTTONUP, 0, MAKELPARAM(35, 35));
    MSG msg{};
    require(PeekMessageW(&msg, input, WindowEffects::selected, WindowEffects::selected, PM_REMOVE) &&
            msg.wParam == source.token, "preview lost the validated activation token");
    require(!effect.consumeSelection(source.token + 1) && effect.consumeSelection(msg.wParam) &&
            !effect.consumeSelection(msg.wParam), "mismatched or repeated selection accepted");
    require(!effect.active() && !IsWindow(popup), "selected preview was not released");
    require(effect.preview(input, {source}, tile, 0, 1), "reopen preview");
    ShowWindow(target, SW_HIDE);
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
    try {
        geometry();
        windows();
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Dock effects: %s\n", error.what());
        return 1;
    }
}
