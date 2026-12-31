// Exercise only test-owned windows. No desktop capture or third-party HWNDs.
#include "window_effects.h"
#include "preview_snapshot.h"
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

void pages(HWND input, const WNDCLASSW& wc, RECT tile)
{
    constexpr uint64_t app = 16, first = 1ull << 40;
    std::array<Fixture, 32> targets{};
    PreviewSnapshot list{1, app};
    WindowEffects effects;
    const auto open = [&] {
        ++list.session;
        require(effects.preview(input, list, tile, 0, 1, true), "open paged snapshot");
        return LPARAM(list.session);
    };
    MSG msg{};
    const auto posted = [&] {
        return PeekMessageW(&msg, input, WindowEffects::selected, WindowEffects::selected, PM_REMOVE);
    };
    const auto enter = [&](size_t index) {
        require(effects.previewKey(VK_RETURN), "Enter escaped");
        effects.tick();
        require(posted() && msg.wParam == first + index && msg.lParam == LPARAM(list.session),
                "wrong session or window");
    };
    for (size_t n : {1, 4, 5, 12, 32}) {
        while (list.targets.size() < n) {
            const auto i = list.targets.size();
            auto& hwnd = targets[i].window;
            hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | (i == 2 ? WS_EX_LAYERED : 0), wc.lpszClassName,
                                   L"Same title", WS_OVERLAPPEDWINDOW,
                                   90, 80, 240, 160, nullptr, nullptr, wc.hInstance, nullptr);
            require(hwnd != nullptr, "create preview source");
            if (i == 2) require(SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA) != FALSE, "set opacity");
            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            UpdateWindow(hwnd);
            list.targets.push_back({{app, first + i, L"App", L"同名窗口", false},
                                    IconSource{app, first + i, hwnd, GetCurrentProcessId()}});
        }
        open();
        require(effects.livePreviews() == std::min<size_t>(4, n), "unbounded or missing DWM registrations");
        require(!effects.previewKey(VK_F4) && effects.previewKey(VK_END), "End or F4 routing");
        require(effects.livePreviews() == (n - 1) % 4 + 1, "stale page registrations");
        enter(n - 1);
        require(!effects.consumeSelection(msg.wParam) && !effects.consumeSelection(msg.wParam, msg.lParam - 1) &&
                effects.consumeSelection(msg.wParam, msg.lParam) && !effects.consumeSelection(msg.wParam, msg.lParam) &&
                !effects.active() && !effects.livePreviews(), "session bypass or repeated activation");
    }

    const auto prior = open();
    require(effects.previewKey(VK_NEXT), "Page Down");
    enter(4);
    const auto latest = open();
    require(!effects.preview(input, list, tile, 0, 1) && effects.previewKey(VK_NEXT), "replayed snapshot");
    enter(4);
    require(!effects.consumeSelection(first + 4, prior) && effects.consumeSelection(first + 4, latest),
            "same token across two openings");
    open();
    require(effects.previewKey(VK_NEXT), "reach fifth target");
    list.targets[4].window.title = L"改名 & 测试";
    list.targets.erase(list.targets.begin());
    open();
    enter(4);
    require(effects.consumeSelection(msg.wParam, msg.lParam), "rename or reorder lost selection");

    open();
    require(effects.previewKey(VK_END), "reach final target");
    DestroyWindow(targets.back().window);
    targets.back().window = nullptr;
    require(effects.previewKey(VK_RETURN) && !posted(), "accepted closed target");
    list.targets.pop_back();
    open();
    open(); // Another reorder/refresh cannot approve the replacement.
    require(effects.previewKey(VK_RETURN) && !posted(), "Enter selected a replacement");
    require(effects.previewKey(VK_HOME) && effects.previewKey(VK_ESCAPE) && !effects.active(), "Esc failed");

    list.targets[0].source.reset();
    open();
    require(effects.livePreviews() == 3 && effects.previewKey(VK_RETURN) && !posted(), "missing source renumbered list");
    require(effects.previewKey(VK_RIGHT), "move past missing source");
    enter(2);
    require(effects.consumeSelection(msg.wParam, msg.lParam), "failed to recover from title-only target");
    // A real, excluded target can still be selected by caption. No DWM relation.
    const auto protectedWindow = targets[2].window;
    require(SetWindowDisplayAffinity(protectedWindow, WDA_EXCLUDEFROMCAPTURE) != FALSE, "protect test target");
    open();
    require(effects.livePreviews() == 2 && effects.previewKey(VK_RIGHT), "captured protected window");
    enter(2);
    require(effects.consumeSelection(msg.wParam, msg.lParam), "protected caption not selectable");
    require(SetWindowDisplayAffinity(protectedWindow, WDA_NONE) != FALSE, "clear protection");
    open();
    HWND popup{};
    while ((popup = FindWindowExW(nullptr, popup, L"VitraWindowEffects", nullptr)))
        if (GetWindow(popup, GW_OWNER) == input) break;
    RECT client{};
    require(popup && GetClientRect(popup, &client), "missing preview popup");
    const auto arrow = MAKELPARAM(client.right - 18, client.bottom - 18);
    SendMessageW(popup, WM_LBUTTONDOWN, MK_LBUTTON, arrow);
    SendMessageW(popup, WM_LBUTTONUP, 0, arrow);
    UpdateWindow(popup);
    SendMessageW(popup, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(35, 35));
    require(effects.previewKey(VK_NEXT), "flip during press");
    SendMessageW(popup, WM_LBUTTONUP, 0, MAKELPARAM(35, 35));
    require(!posted(), "press crossed pages");
    enter(9);
    require(effects.previewKey(VK_ESCAPE) && !effects.consumeSelection(msg.wParam, msg.lParam),
            "canceled pending selection survived");
    std::puts("DWM pages 1/4/5/12/32, fallback captions, token focus and stale-session rejection passed");
}

// Exercise the real popup, owned source and SC_MINIMIZE at deterministic
// QPC samples. The fixture plays the owner and alone can restore the source.
double motionNow{};
void interruptions(HWND input, const WNDCLASSW& wc, RECT tile)
{
    // Hosted runners can disable system animation. Supply a preference only
    // to this fixture, leaving desktop settings and exclusion checks intact.
    WindowEffects effects([] { return motionNow; }, [] { return true; });
    uint64_t previous{};
    enum class Interrupt { restore, revoke, protectedSource, destroy, display, external, moved };
    const auto run = [&](double at, bool reverse) {
        for (auto action : {Interrupt::restore, Interrupt::revoke, Interrupt::destroy, Interrupt::display,
                            Interrupt::external, Interrupt::moved, Interrupt::protectedSource}) {
            if (!reverse && action == Interrupt::restore) continue;
            const bool protect = action == Interrupt::protectedSource;
            Fixture app{CreateWindowExW(WS_EX_TOOLWINDOW | (protect ? WS_EX_LAYERED : 0),
                                        wc.lpszClassName, L"Motion", WS_OVERLAPPEDWINDOW,
                                        90, 80, 350, 260, nullptr, nullptr, wc.hInstance, nullptr)};
            const auto hwnd = app.window;
            require(hwnd != nullptr, "create motion fixture");
            if (protect) require(SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA) != FALSE, "set opacity");
            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            UpdateWindow(hwnd);
            const IconSource source{16, 77, hwnd, GetCurrentProcessId()};
            const auto calls = minimized;
            motionNow = 10.;
            require(effects.minimize(input, source, tile, 0, 1) && effects.animating(), "missing minimize flight");
            const auto session = effects.flightSession();
            require(session > previous && !effects.turnBack(previous, source, tile, 0), "reused flight session");
            previous = session;
            require(effects.minimize(input, source, tile, 0, 1) && effects.flightSession() == session,
                    "repeated minimize restarted flight");
            MSG msg{};
            require(PeekMessageW(&msg, hwnd, WM_SYSCOMMAND, WM_SYSCOMMAND, PM_REMOVE), "missing command");
            DispatchMessageW(&msg);
            require(minimized == calls + 1 && IsIconic(hwnd) &&
                    !PeekMessageW(&msg, hwnd, WM_SYSCOMMAND, WM_SYSCOMMAND, PM_REMOVE), "duplicate minimize");
            effects.tick();
            motionNow += at;
            require(!effects.tickMotion() && effects.animating(), "flight terminated before interruption");
            HWND popup{};
            while ((popup = FindWindowExW(nullptr, popup, L"VitraWindowEffects", nullptr)))
                if (GetWindow(popup, GW_OWNER) == input) break;
            require(popup && IsWindowVisible(popup), "missing cover");
            auto stale = source;
            ++stale.pid;
            require(!effects.turnBack(session, stale, tile, 0), "wrong PID reversed flight");
            stale = source;
            ++stale.token;
            require(!effects.turnBack(session, stale, tile, 0), "wrong token reversed flight");
            if (reverse) {
                require(effects.turnBack(session, source, tile, 0) && effects.turnBack(session, source, tile, 0),
                        "turn in flight");
                motionNow += at / 2;
                require(!effects.tickMotion() && effects.animating(), "early landing");
            }
            if (action == Interrupt::moved) {
                auto shifted = tile;
                OffsetRect(&shifted, 25, 0);
                require(!effects.turnBack(session, source, shifted, 0), "followed stale icon");
            }
            if (action == Interrupt::revoke) effects.close(); // I's F4 and lock path
            if (protect) require(SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE) != FALSE,
                                 "protect a source during flight");
            if (action == Interrupt::destroy) {
                DestroyWindow(hwnd);
                app.window = nullptr;
            }
            if (action == Interrupt::display) {
                SendMessageW(popup, WM_DISPLAYCHANGE, 32, MAKELPARAM(1280, 720));
                require(!IsWindowVisible(popup), "display change left a cover");
            }
            if (action == Interrupt::external) ShowWindow(hwnd, SW_RESTORE);
            motionNow += action == Interrupt::restore ? at / 2 + .005 : .001;
            const auto ready = effects.tickMotion();
            require(!effects.active() && !IsWindow(popup) && !effects.tickMotion() &&
                    !effects.turnBack(session, source, tile, 0), "residual flight or request");
            if (action == Interrupt::restore) {
                require(ready && ready->session == session && ready->app == source.app && ready->token == source.token &&
                        ready->pid == source.pid && ready->hwnd == hwnd && IsIconic(hwnd), "invalid landing");
                ShowWindow(hwnd, SW_RESTORE);
                require(!IsIconic(hwnd) && IsWindowVisible(hwnd), "owner could not restore");
            } else require(!ready, "cancellation emitted a stale restore");
            require(minimized == calls + 1, "second minimize after reversal");
        }
    };
    for (double at : {.020, .220, .380}) {
        run(at, false);
        run(at, true);
    }
    std::puts("DWM 39 cases at 20/220/380 ms: both directions, restore, revoke, protection, close, display and moved tile passed");
}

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
    pages(input, wc, tile);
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
    BOOL enabled{};
    if (!SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) || !enabled) {
        require(!effect.flightSession() && !effect.active(), "ignored system reduced motion");
        std::puts("System animations disabled: direct minimize with no overlay passed");
    }
    require(PeekMessageW(&msg, target, WM_SYSCOMMAND, WM_SYSCOMMAND, PM_REMOVE), "missing minimize command");
    DispatchMessageW(&msg);
    require(minimized == 1 && IsIconic(target), "command did not minimize the test window");
    effect.tick();
    ShowWindow(target, SW_RESTORE);
    effect.tick();
    require(!effect.active() && minimized == 1, "restore did not cancel the flight");
    interruptions(input, wc, tile);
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
