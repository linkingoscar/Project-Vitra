// Exercise only test-owned windows. No desktop capture or third-party HWNDs.
#include "window_effects.h"
#include "preview_snapshot.h"
#include "preview_recipient.h"
#include "visuals.h"
#include "lume_dock_spring.h"

#include <dwmapi.h>
#include <uxtheme.h>
#include <oleacc.h>
#include <wrl/client.h>
#include <cstdio>
#include <stdexcept>

#pragma comment(lib, "oleacc.lib")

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

HWND effectPopup(HWND input)
{
    HWND popup{};
    while ((popup = FindWindowExW(nullptr, popup, L"VitraWindowEffects", nullptr)))
        if (GetWindowThreadProcessId(popup, nullptr) == GetCurrentThreadId() &&
            GetWindow(popup, GW_OWNER) == input) break;
    return popup;
}

void announced(HWND input, const wchar_t* title, const wchar_t* position, const wchar_t* status)
{
    const auto popup = effectPopup(input);
    wchar_t name[96]{};
    require(popup && GetWindowTextW(popup, name, ARRAYSIZE(name)) && !wcsstr(name, title) &&
            wcsstr(name, position) && wcsstr(name, status), "incorrect or private top-level text");
    Microsoft::WRL::ComPtr<IAccessible> client;
    require(SUCCEEDED(AccessibleObjectFromWindow(popup, DWORD(OBJID_CLIENT), IID_PPV_ARGS(client.GetAddressOf()))) &&
            client, "missing accessibility client");
    VARIANT self{};
    self.vt = VT_I4;
    self.lVal = CHILDID_SELF;
    BSTR label{};
    const auto result = client->get_accName(self, &label);
    const bool match = SUCCEEDED(result) && label && wcsstr(label, title) && wcsstr(label, position) &&
                       wcsstr(label, status);
    SysFreeString(label);
    require(match, "MSAA lost current caption, position or status");
}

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

    // Isolate a real 12-window group, leaving a token gap for a replacement.
    const auto saved = list.targets;
    list.targets.resize(12);
    list.targets.erase(list.targets.begin() + 5);
    list.targets.push_back(saved[12]);
    open();
    require(effects.previewKey(VK_NEXT), "second page");
    announced(input, L"同名窗口", L"5/12", L"第 2/3 页");
    list.targets.erase(list.targets.begin() + 4);
    open();
    announced(input, L"同名窗口", L"5/11", L"请重新选择");
    require(effects.previewKey(VK_RETURN) && !posted(), "removed fifth selected its successor");
    list.targets.insert(list.targets.begin() + 4, saved[5]);
    // The surviving sixth token is still in focus, but still guarded.
    open();
    announced(input, L"同名窗口", L"6/12", L"请重新选择");
    require(effects.previewKey(VK_SPACE) && !posted(), "refresh armed a replacement");
    require(effects.previewKey(VK_LEFT), "reselect fifth");
    enter(5);
    require(effects.consumeSelection(msg.wParam, msg.lParam), "explicit move did not reselect");

    open();
    require(effects.previewKey(VK_NEXT), "refocus fifth");
    list.targets[4] = saved[4]; // old and new windows occupy the exact same slot
    open();
    announced(input, L"同名窗口", L"5/12", L"请重新选择");
    const auto panel = effectPopup(input);
    SendMessageW(panel, WM_MOUSEMOVE, 0, MAKELPARAM(250, 35));
    require(effects.previewKey(VK_RETURN) && !posted(), "passive pointer armed a replacement");
    SendMessageW(panel, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(35, 35));
    SendMessageW(panel, WM_LBUTTONUP, 0, MAKELPARAM(35, 35));
    require(posted() && msg.wParam == first + 4 && effects.consumeSelection(msg.wParam, msg.lParam),
            "explicit click rejected after replacement");

    open();
    require(effects.previewKey(VK_END), "focus before deletion");
    list.targets.pop_back();
    open();
    for (WPARAM key : {VK_END, VK_NEXT, VK_RIGHT, VK_DOWN}) {
        require(effects.previewKey(key) && effects.previewKey(VK_RETURN) && !posted(), "boundary key armed Enter");
        announced(input, L"同名窗口", L"11/11", L"请重新选择");
    }
    require(effects.previewKey(VK_HOME), "focus first");
    list.targets.erase(list.targets.begin());
    open();
    require(effects.previewKey(VK_HOME) && effects.previewKey(VK_SPACE) && !posted(), "Home armed Space");
    effects.close();

    // Keep this opening alive while the selected owner changes state. A
    // rebuilt snapshot would hide a stale keyboard cursor or MSAA label.
    list.targets.assign(saved.begin(), saved.begin() + 12);
    list.targets[4].window.title = L"第五个窗口";
    list.targets[5].window.title = L"相邻窗口";
    const auto owner = targets[4].window;
    const auto focus = GetFocus();
    open();
    const auto picker = effectPopup(input);
    require(picker && !effects.animating() && effects.previewKey(VK_NEXT), "reduced second page");
    const auto current = [&](const wchar_t* status) {
        const auto until = GetTickCount64() + 2000;
        for (;;) {
            wchar_t name[96]{};
            require(!effects.tickMotion() && effects.previewing() && !effects.animating() &&
                    effects.livePreviews() == 4 && effectPopup(input) == picker && GetFocus() == focus &&
                    GetWindowTextW(picker, name, ARRAYSIZE(name)), "live picker lost focus or visible page");
            if (wcsstr(name, status)) break;
            require(GetTickCount64() < until, "owner status did not refresh in place");
            Sleep(10);
        }
        announced(input, L"第五个窗口", L"5/12", status);
    };
    current(L"实时预览");
    EnableWindow(owner, FALSE);
    require(effects.previewKey(VK_RETURN) && !posted(), "disabled owner accepted before refresh");
    current(L"暂不可切换");
    require(effects.previewKey(VK_SPACE) && !posted() && effects.previewKey(VK_RIGHT), "disabled Space");
    announced(input, L"相邻窗口", L"6/12", L"实时预览");
    require(effects.previewKey(VK_LEFT), "return to disabled owner");
    current(L"暂不可切换");
    EnableWindow(owner, TRUE);
    current(L"实时预览");
    EnableWindow(owner, FALSE);
    current(L"暂不可切换");
    Fixture dialog{CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"Modal", WS_POPUP | WS_CAPTION,
                                 105, 100, 180, 110, owner, nullptr, wc.hInstance, nullptr)};
    require(dialog.window != nullptr, "modal fixture");
    ShowWindow(dialog.window, SW_SHOWNOACTIVATE);
    current(L"有对话框");
    enter(4);
    HWND recipient = owner;
    require(!effects.consumeSelection(msg.wParam, msg.lParam - 1, &recipient) && !recipient &&
            effects.consumeSelection(msg.wParam, msg.lParam, &recipient) && recipient == dialog.window &&
            !effects.consumeSelection(msg.wParam, msg.lParam, &recipient) && !recipient &&
            !effects.livePreviews() && !IsWindow(picker), "modal recipient not bound to one opening");

    // Same owner, token, caption and bounds, but a different enabled dialog.
    // Change it after confirmation and before the posted selection is consumed.
    open();
    require(effects.previewKey(VK_NEXT), "revisit first dialog");
    enter(4);
    EnableWindow(dialog.window, FALSE);
    Fixture replacement{CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"Modal", WS_POPUP | WS_CAPTION,
                                      105, 100, 180, 110, owner, nullptr, wc.hInstance, nullptr)};
    require(replacement.window != nullptr, "second modal fixture");
    ShowWindow(replacement.window, SW_SHOWNOACTIVATE);
    recipient = dialog.window;
    require(previewRecipient(*list.targets[4].source) == replacement.window &&
            !effects.consumeSelection(msg.wParam, msg.lParam, &recipient) && !recipient &&
            !effects.active() && !effects.livePreviews() && !effectPopup(input), "redirected to replacement dialog");
    EnableWindow(replacement.window, FALSE);
    ShowWindow(replacement.window, SW_HIDE);
    EnableWindow(dialog.window, TRUE);
    require(previewRecipient(*list.targets[4].source) == dialog.window &&
            !effects.consumeSelection(msg.wParam, msg.lParam, &recipient) && !recipient, "replayed dialog switch");
    std::puts("W5 live page 2: reduced motion, disabled owner, keyboard/MSAA, modal replacement before consumption and release passed");

    list.targets = saved;
    open();
    require(effects.previewKey(VK_NEXT), "revisit modal");
    enter(4);
    ShowWindow(dialog.window, SW_HIDE);
    require(!effects.consumeSelection(msg.wParam, msg.lParam), "lost modal redirected activation");
    open();
    require(effects.previewKey(VK_NEXT) && effects.previewKey(VK_RETURN) && !posted(), "accepted disabled owner");
    announced(input, L"同名窗口", L"5/32", L"暂不可切换");
    effects.close();
    EnableWindow(owner, TRUE);
    open();
    require(effects.previewKey(VK_NEXT), "revisit enabled owner");
    enter(4);
    EnableWindow(owner, FALSE);
    require(!effects.consumeSelection(msg.wParam, msg.lParam), "denied activation accepted");
    EnableWindow(owner, TRUE);
    require(!effects.consumeSelection(msg.wParam, msg.lParam), "denied action replayed");
    open();
    enter(0);
    ShowWindow(input, SW_HIDE);
    require(!effects.consumeSelection(msg.wParam, msg.lParam), "hidden panel authorized selection");
    ShowWindow(input, SW_SHOWNOACTIVATE);
    require(!effects.active() && !effects.consumeSelection(msg.wParam, msg.lParam),
            "reopening panel replayed denied selection");
    open();
    enter(0);
    EnableWindow(input, FALSE);
    recipient = targets[0].window;
    require(!effects.consumeSelection(msg.wParam, msg.lParam, &recipient) && !recipient,
            "disabled preview panel authorized a pending selection");
    EnableWindow(input, TRUE);
    require(!effects.active() && !effects.livePreviews() && !effectPopup(input) &&
            !effects.consumeSelection(msg.wParam, msg.lParam, &recipient), "panel re-enable replayed selection");
    std::puts("W3: page-two removal, same-slot replacement, explicit reselection, disabled/modal owners and MSAA passed");

    const auto prior = open();
    require(effects.previewKey(VK_NEXT), "Page Down");
    enter(4);
    effects.close();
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
    announced(input, L"同名窗口", L"2/30", L"仅标题");
    enter(2);
    require(effects.consumeSelection(msg.wParam, msg.lParam), "protected caption not selectable");
    require(SetWindowDisplayAffinity(protectedWindow, WDA_NONE) != FALSE, "clear protection");
    open();
    const auto popup = effectPopup(input);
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
    open();
    const auto closing = effectPopup(input);
    require(closing && effects.previewKey(VK_NEXT) && effects.livePreviews() == 4, "missing visible close fixture");
    enter(5); // The first token was removed from this snapshot.
    SendMessageW(closing, WM_CLOSE, 0, 0);
    recipient = owner;
    require(!IsWindowVisible(closing) && !effects.livePreviews() &&
            !effects.consumeSelection(msg.wParam, msg.lParam, &recipient) && !recipient &&
            !effects.tickMotion() && !effects.active() && !IsWindow(closing), "close retained visible links or intent");
    std::puts("W5 disabled panel refused pending choice, WM_CLOSE released 4 visible links before the next tick");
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
    enum class Path { minimize, turn, independent };
    enum class Interrupt { restore, revoke, protectedSource, destroy, display, external, moved,
                           dpi, disabled, reduced, timeout };
    const auto run = [&](double at, Path path) {
        for (auto action : {Interrupt::restore, Interrupt::revoke, Interrupt::destroy, Interrupt::display,
                            Interrupt::external, Interrupt::moved, Interrupt::protectedSource,
                            Interrupt::dpi, Interrupt::disabled, Interrupt::reduced, Interrupt::timeout}) {
            if (path == Path::minimize && action == Interrupt::restore) continue;
            if (path != Path::independent && action >= Interrupt::dpi) continue;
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
            auto session = effects.flightSession();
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
            if (path == Path::independent) {
                const auto old = effectPopup(input);
                motionNow += .405;
                require(old && !effects.tickMotion() && !effects.active() && !IsWindow(old) && IsIconic(hwnd),
                        "minimize never finished");
                require(effects.beginRestore(input, source, tile, 0, 1), "no independent restore");
                session = effects.flightSession();
                require(session > previous && !effects.turnBack(previous, source, tile, 0),
                        "completed minimize affected later restore");
                previous = session;
            }
            motionNow += at;
            require(!effects.tickMotion() && effects.animating(), "flight terminated before interruption");
            const auto popup = effectPopup(input);
            require(popup && IsWindowVisible(popup), "missing cover");
            auto stale = source;
            ++stale.pid;
            require(!effects.turnBack(session, stale, tile, 0), "wrong PID reversed flight");
            stale = source;
            ++stale.token;
            require(!effects.turnBack(session, stale, tile, 0), "wrong token reversed flight");
            if (path == Path::turn) {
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
            if (action == Interrupt::dpi) SendMessageW(popup, WM_DPICHANGED, MAKELONG(144, 144), 0);
            if (action == Interrupt::reduced) SendMessageW(popup, WM_SETTINGCHANGE, SPI_SETCLIENTAREAANIMATION, 0);
            if (action == Interrupt::disabled) EnableWindow(hwnd, FALSE);
            if (action == Interrupt::timeout) motionNow += 2.;
            if (action == Interrupt::restore) motionNow += path == Path::turn ? at / 2 + .005 : .405 - at;
            else motionNow += .001;
            const auto ready = effects.tickMotion();
            require(!effects.active() && !IsWindow(popup) && !effects.tickMotion() &&
                    !effects.turnBack(session, source, tile, 0), "residual flight or request");
            if (action == Interrupt::restore) {
                require(ready && ready->session == session && ready->app == source.app && ready->token == source.token &&
                        ready->pid == source.pid && ready->hwnd == hwnd && IsIconic(hwnd), "invalid landing");
                ShowWindow(hwnd, SW_RESTORE);
                require(!IsIconic(hwnd) && IsWindowVisible(hwnd), "owner could not restore");
            } else require(!ready, "cancellation emitted a stale restore");
            require(minimized == calls + 1 && (!app.window ||
                    !PeekMessageW(&msg, hwnd, WM_SYSCOMMAND, WM_SYSCOMMAND, PM_REMOVE)), "unexpected system command");
        }
    };
    for (double at : {.020, .220, .380}) {
        run(at, Path::minimize);
        run(at, Path::turn);
        run(at, Path::independent);
    }
    std::puts("DWM 39 cases at 20/220/380 ms: both directions, restore, revoke, protection, close, display and moved tile passed");
    std::puts("W4 DWM 33 independent cases after completed minimize at 20/220/380 ms including DPI, reduced motion, disabled and timeout passed");
}

void independentRestore(HWND input, const WNDCLASSW& wc)
{
    Fixture app{CreateWindowExW(0, wc.lpszClassName, L"Restore", WS_OVERLAPPEDWINDOW,
                                160, 140, 360, 260, nullptr, nullptr, wc.hInstance, nullptr)};
    const auto hwnd = app.window;
    require(hwnd != nullptr, "create restore fixture");
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    UpdateWindow(hwnd);
    const IconSource source{16, 78, hwnd, GetCurrentProcessId()};
    const RECT bottom{300, 460, 340, 500};
    WindowEffects effects([] { return motionNow; }, [] { return true; });
    require(!effects.beginRestore(input, source, bottom, 0, 1), "accepted a restored window");
    ShowWindow(hwnd, SW_SHOWMINNOACTIVE);
    WindowEffects reduced([] { return motionNow; }, [] { return false; });
    auto stale = source;
    ++stale.pid;
    require(!reduced.beginRestore(input, source, bottom, 0, 1) && !reduced.flightSession() &&
            !effects.beginRestore(input, stale, bottom, 0, 1) &&
            !effects.beginRestore(input, source, {}, 0, 1) &&
            !effects.beginRestore(input, source, bottom, 4, 1) &&
            !effects.beginRestore(input, source, bottom, 0, 0) &&
            !effects.beginRestore(input, source, {-60000, 0, -59960, 40}, 0, 1) &&
            !effects.active() && !effectPopup(input) && IsIconic(hwnd), "unsafe restore fallback");

    const POINT centers[]{{320, 480}, {320, 60}, {70, 260}, {610, 260}};
    const auto handles = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    const auto users = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    uint64_t previous{};
    for (unsigned edge = 0; edge < 4; ++edge) {
        for (float dpi : {1.f, 1.25f, 1.5f, 2.f}) {
            const auto [x, y] = centers[edge];
            const LONG r = std::lround(20 * dpi);
            const RECT tile{x - r, y - r, x + r, y + r};
            motionNow = 20;
            require(effects.beginRestore(input, source, tile, edge, dpi), "restore after idle");
            const auto session = effects.flightSession();
            const auto popup = effectPopup(input);
            DWORD affinity{};
            BYTE alpha{};
            require(session > previous && popup && !effects.tickMotion() && IsIconic(hwnd) &&
                    GetWindowDisplayAffinity(popup, &affinity) && affinity == WDA_EXCLUDEFROMCAPTURE &&
                    GetLayeredWindowAttributes(popup, nullptr, &alpha, nullptr) && !alpha,
                    "unprotected or visible first frame");
            previous = session;
            motionNow += .20;
            RECT mask{};
            require(!effects.tickMotion() && IsIconic(hwnd) && GetWindowRgnBox(popup, &mask) > NULLREGION &&
                    GetLayeredWindowAttributes(popup, nullptr, &alpha, nullptr) && alpha,
                    "missing restore silhouette");
            motionNow += .205;
            const auto ready = effects.tickMotion();
            require(ready && ready->session == session && ready->token == source.token &&
                    ready->app == source.app && ready->hwnd == hwnd && ready->pid == source.pid &&
                    IsIconic(hwnd) && !effects.flightSession() && !IsWindow(popup) && !effects.tickMotion(),
                    "restore activated the source or left stale work");
        }
    }
    // A delayed tick from a vanished display can coincide with the next
    // explicit request for the same minimized HWND. Keep the clock running.
    RECT panel{};
    require(GetWindowRect(input, &panel), "read test panel position");
    const auto movePanel = [&](LONG x) {
        require(SetWindowPos(input, nullptr, x, panel.top, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER),
                "move test panel");
    };
    enum class Cancel { lostMonitor, displayThenRevoke, revoke };
    for (auto cause : {Cancel::lostMonitor, Cancel::displayThenRevoke, Cancel::revoke}) {
        const double began = motionNow;
        require(effects.beginRestore(input, source, bottom, 0, 1), "start interruptible restore");
        const auto obsolete = effects.flightSession();
        const auto popup = effectPopup(input);
        motionNow = began + .220;
        RECT mask{};
        require(obsolete > previous && popup && !effects.tickMotion() && IsWindowVisible(popup) &&
                GetWindowRgnBox(popup, &mask) > NULLREGION && IsIconic(hwnd), "no in-flight restore to cancel");
        if (cause == Cancel::lostMonitor) {
            // No broadcast. Lose the anchor monitor using only our own panel.
            movePanel(GetSystemMetrics(SM_XVIRTUALSCREEN) - (panel.right - panel.left) - 64);
            require(!MonitorFromWindow(input, MONITOR_DEFAULTTONULL) && !effects.tickMotion(),
                    "monitor loss emitted restore");
            movePanel(panel.left);
        } else {
            if (cause == Cancel::displayThenRevoke) {
                SendMessageW(popup, WM_DISPLAYCHANGE, 32, MAKELPARAM(1280, 720));
                require(!effects.flightSession() && !IsWindowVisible(popup), "display broadcast left a session");
            }
            effects.close(); // I's cancelEffects, before the next frame
        }
        require(!effects.active() && !effects.flightSession() && !IsWindow(popup) && !effectPopup(input) &&
                IsIconic(hwnd) && !effects.tickMotion() && !effects.turnBack(obsolete, source, bottom, 0),
                "reconnected panel revived cancelled restore");
        if (cause == Cancel::revoke) {
            motionNow = began + .405;
            require(!effects.tickMotion() && !effectPopup(input) && IsIconic(hwnd),
                    "revoked restore landed without a new request");
        }
        const double restart = motionNow;
        require(effects.beginRestore(input, source, bottom, 0, 1), "fresh restore after cancellation");
        const auto fresh = effects.flightSession();
        motionNow = restart + .185; // old landing time for the two display cases
        require(fresh > obsolete && !effects.turnBack(obsolete, source, bottom, 0) && !effects.tickMotion() &&
                effects.flightSession() == fresh && IsIconic(hwnd), "old deadline consumed new request");
        motionNow = restart + .405;
        const auto ready = effects.tickMotion();
        require(ready && ready->session == fresh && ready->hwnd == hwnd && ready->token == source.token &&
                !effects.tickMotion() && !effectPopup(input) && IsIconic(hwnd), "fresh intent was not unique");
        previous = fresh;
    }
    require(GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS) <= handles + 3 &&
            GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS) <= users + 3, "restore leaked GDI or USER objects");
    std::puts("W4 DWM 4 edges x 100/125/150/200% physical tiles, reduced motion, one-shot intent and GDI cleanup passed");
    std::puts("W5 DWM at 220 ms: monitor loss, display change plus revoke, revoke only, stale deadlines and fresh sessions passed");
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
    const auto popup = effectPopup(input);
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
        const auto current = effectPopup(input);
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
    independentRestore(input, wc);
    std::puts("DWM thumbnail, stale identities, activation, minimize and restore passed");
}
}

int main()
{
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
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
