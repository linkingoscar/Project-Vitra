// A separate instance of this executable supplies all HWNDs and WinEvents.
// No external application is queried by the hook or controlled by the test.
#include "window_events.h"
#include "shell/displays.h"

#include <oleacc.h>
#include <cstdio>
#include <cwchar>
#include <initializer_list>
#include <stdexcept>
#include <string>

namespace {
using namespace vitra::dock;
constexpr auto windowClass = L"VitraDockEventsFixture";
constexpr UINT command = WM_APP + 1;
enum Operation : WPARAM { burst, minimize, maximize, cover, shrink, hide, retire };

void require(bool pass, const char* reason)
{
    if (!pass) throw std::runtime_error(reason);
}

LRESULT CALLBACK fixtureProc(HWND window, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == WM_TIMER || msg == WM_CLOSE) {
        PostQuitMessage(msg == WM_TIMER ? 1 : 0);
        return 0;
    }
    if (msg != command) return DefWindowProcW(window, msg, w, l);
    if (w == burst) {
        for (int i = 0; i < 256; ++i)
            NotifyWinEvent(EVENT_OBJECT_NAMECHANGE, window, OBJID_WINDOW, CHILDID_SELF);
    } else if (w == retire) {
        // Keep the raw HWND valid to simulate immediate handle reuse.
        NotifyWinEvent(EVENT_OBJECT_DESTROY, window, OBJID_WINDOW, CHILDID_SELF);
    } else if (w == minimize) {
        ShowWindow(window, SW_MINIMIZE);
    } else if (w == maximize) {
        ShowWindow(window, SW_MAXIMIZE);
        SetForegroundWindow(window);
    } else if (w == hide) {
        ShowWindow(window, SW_HIDE);
    } else {
        MONITORINFO info{sizeof(info)};
        if (!GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &info)) return FALSE;
        if (IsZoomed(window)) ShowWindow(window, SW_RESTORE);
        SetWindowLongPtrW(window, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        const RECT r = info.rcMonitor;
        if (!SetWindowPos(window, HWND_TOP, r.left, r.top, r.right - r.left - (w == cover ? 0 : 80),
                          r.bottom - r.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW)) return FALSE;
        SetForegroundWindow(window);
    }
    return TRUE;
}

int fixture()
{
    FreeConsole();
    WNDCLASSW wc{};
    wc.lpfnWndProc = fixtureProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = windowClass;
    if (!RegisterClassW(&wc)) return 1;
    HWND window = CreateWindowExW(WS_EX_APPWINDOW, windowClass, std::to_wstring(GetCurrentProcessId()).c_str(),
                                  WS_OVERLAPPEDWINDOW, 24, 24, 240, 180, nullptr, nullptr, wc.hInstance, nullptr);
    if (!window || !SetTimer(window, 1, 25000, nullptr)) return 1;
    ShowWindow(window, SW_SHOWNORMAL);
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
    return int(msg.wParam);
}

template<class Predicate>
void waitFor(Predicate ready, const char* reason)
{
    const auto end = GetTickCount64() + 4000;
    while (!ready()) {
        require(GetTickCount64() < end, reason);
        Sleep(5);
    }
}

void twoDisplays()
{
    using namespace coverage;
    const RECT a{-3840, 0, 0, 2160}, b{0, 0, 1920, 1080};
    const MONITORINFO left{sizeof(MONITORINFO), a, {-3840, 0, 0, 2072}};
    const MONITORINFO right{sizeof(MONITORINFO), b, {0, 0, 1920, 1040}};
    const Candidate film{a, a, a, WS_POPUP, WS_EX_APPWINDOW, false, true};
    const Candidate browser{b, b, {0, 48, 1920, 1040}, WS_OVERLAPPEDWINDOW, WS_EX_APPWINDOW, true, true};
    const auto cover = [](RECT r, DWORD extended = 0u) {
        return Candidate{r, r, {r.left, r.top+38, r.right, r.bottom}, WS_OVERLAPPEDWINDOW, extended,
                         false, true};
    };
    const auto check = [](const MONITORINFO& screen, std::initializer_list<Candidate> stack) {
        Survey survey(screen);
        for (const auto& window : stack) if (survey.visit(window)) break;
        return survey.fullscreen();
    };
    require(check(left, {browser, film}) && !check(right, {browser, film}),
            "foreground on B changed A or suppressed B");
    require(check(left, {cover({-400, 120, 800, 560}), cover({-820, 0, -460, 420}), film}),
            "overlap or floating utility masked movie");
    const auto first = cover({-3840, 0, -1920, 2072});
    const auto second = cover({-1920, 0, 0, 2072});
    require(!check(left, {first, second, film}) && check(left, {first, film, second}) &&
            !check(left, {cover(left.rcWork), film}), "opaque Z-order or tiled occlusion");
    require(check(left, {cover(left.rcWork, WS_EX_LAYERED), film}), "transparent front panel hid movie");
    for (const auto hidden : {Visibility::Hidden, Visibility::Minimized, Visibility::Cloaked,
                              Visibility::OtherDesktop}) {
        auto candidate = film;
        candidate.visibility = hidden;
        require(!check(left, {browser, candidate}), "inactive window blocked monitor");
        auto blocker = cover(left.rcWork);
        blocker.visibility = hidden;
        require(check(left, {blocker, film}), "inactive window authorized capture");
    }
    auto unknown = cover(left.rcWork);
    unknown.visibility = Visibility::Unknown;
    auto pending = film;
    pending.clientKnown = false;
    pending.visibility = Visibility::Unknown;
    require(check(left, {unknown, film}) && check(left, {pending}),
            "uncertain state released fullscreen protection");
    std::puts("Dock per-display coverage: independent focus, overlap, tiles, cloaking and desktop isolation passed");
}

void run()
{
    twoDisplays();
    const RECT screen{-1920, 0, 0, 1080}, work{-1920, 0, 0, 1040}, overhang{-1928, -8, 8, 1088};
    require(!atrium::IsFullscreenWindowBounds(overhang, work, screen, work, WS_OVERLAPPEDWINDOW, true) &&
            !atrium::IsFullscreenWindowBounds(overhang, screen, screen, screen, WS_OVERLAPPEDWINDOW, true) &&
            atrium::IsFullscreenWindowBounds(screen, screen, screen, work, WS_POPUP, false),
            "maximized frame, hidden taskbar or negative-origin monitor misclassified");

    HWND owner = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    require(owner != nullptr, "missing notification target");
    wchar_t file[1024]{};
    const auto n = GetModuleFileNameW(nullptr, file, ARRAYSIZE(file));
    require(n && n < ARRAYSIZE(file), "missing event fixture executable");
    std::wstring line = L"\"" + std::wstring(file) + L"\" --fixture";
    PROCESS_INFORMATION pi{};
    STARTUPINFOW startup{sizeof(startup)};
    require(CreateProcessW(file, line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &pi),
            "event fixture launch failed");
    CloseHandle(pi.hThread);
    struct Cleanup {
        HANDLE process;
        HWND window{};
        ~Cleanup() {
            if (window) PostMessageW(window, WM_CLOSE, 0, 0);
            WaitForSingleObject(process, 3000);
            CloseHandle(process);
        }
    } child{pi.hProcess};
    const auto title = std::to_wstring(pi.dwProcessId);
    waitFor([&] {
        child.window = FindWindowW(windowClass, title.c_str());
        DWORD pid{};
        return child.window && GetWindowThreadProcessId(child.window, &pid) &&
               pid == pi.dwProcessId && IsWindowVisible(child.window);
    }, "missing event fixture window");
    const auto send = [&](Operation op) {
        DWORD_PTR result{};
        require(SendMessageTimeoutW(child.window, command, op, 0, SMTO_BLOCK | SMTO_ABORTIFHUNG,
                                    2000, &result) && result, "fixture command failed");
    };
    WindowEvents events;
    bool retired{};
    require(!events.start(nullptr) && !events.active() && !events.start(child.window) &&
            events.start(owner, pi.dwProcessId, [&](HWND window) {
                if (window == child.window) retired = true;
            }) && events.active(), "hook registration failed");
    WPARAM ticket{};
    unsigned count{};
    const auto pump = [&] {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.hwnd == owner && msg.message == WindowEvents::changed) {
                ++count;
                ticket = msg.wParam;
                require(ticket && !msg.lParam, "notification leaked event data");
            } else DispatchMessageW(&msg);
        }
    };
    const auto next = [&] {
        waitFor([&] { pump(); return count > 0; }, "window event was missed");
        require(count == 1, "multiple outstanding notifications");
        count = 0;
        return ticket;
    };
    const auto start = GetTickCount64();
    send(burst);
    const auto old = next();
    const auto latency = GetTickCount64() - start;
    send(burst);
    pump();
    require(!count && !events.consume(0), "unacknowledged event was posted twice");
    send(retire);
    waitFor([&] { pump(); return retired; }, "destroy lost behind pending refresh");
    require(!count && events.waiting(old), "destroy bypassed refresh coalescing");
    retired = false;
    events.stop();
    require(!events.active() && !events.consume(old) && events.start(owner, pi.dwProcessId),
            "stale notification survived restart");
    send(retire);
    const auto fresh = next();
    require(!retired, "retired listener survived restart");
    require(!events.consume(old) && events.consume(fresh) && !events.consume(fresh),
            "notification generation was not single-use");
    std::printf("Dock WinEvents: 512 name changes, one pending refresh, first burst %llu ms\n", latency);

    const auto monitor = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    send(minimize);
    require(events.consume(next()) && IsIconic(child.window), "minimize was not observed");
    send(maximize);
    require(events.consume(next()), "restore event lost");
    waitFor([&] { return GetForegroundWindow() == child.window && IsZoomed(child.window); },
            "fixture could not take foreground");
    require(!primaryFullscreen(owner, monitor), "normal maximized window detected as fullscreen");
    send(cover);
    require(primaryFullscreen(owner, monitor, true), "capture restart reused stale fullscreen state");
    require(events.consume(next()), "fullscreen transition event lost");
    waitFor([&] { return primaryFullscreen(owner, monitor); }, "borderless fullscreen not detected");
    require(!primaryFullscreen(child.window, monitor) && !primaryFullscreen(owner, nullptr),
            "own window or invalid display detected as fullscreen");
    send(shrink);
    require(events.consume(next()) && !primaryFullscreen(owner, monitor), "foreground resize not observed");
    send(hide);
    require(events.consume(next()) && !IsWindowVisible(child.window), "hidden window not observed");
    events.stop();
    send(burst);
    pump();
    require(!count, "notification after stop");
    DestroyWindow(owner);
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (argc == 2 && std::wcscmp(argv[1], L"--fixture") == 0) return fixture();
    try {
        run();
        std::puts("Dock events, coalescing, fullscreen transitions and teardown passed");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Dock events: %s\n", e.what());
        return 1;
    }
}
