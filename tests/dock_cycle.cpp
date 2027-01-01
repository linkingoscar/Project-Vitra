// End-to-end fixture. Only the controller and its synthetic Dock own test
// windows. There is no desktop capture, pointer injection or permanent pin.
#include <windows.h>
#include <wincrypt.h>
#include <dpapi.h>
#include <dwmapi.h>
#include "dock_pin_fixture.h"
#include "e13/i/profile_cleanup.h"
#include "e13/r/display_replay.h"
#include "dock_fixture_model.h"
#include "e13/w/preview_name.h"
#include "material_editor.h"
#include "desktop_session.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
namespace fs = std::filesystem;

void require(bool value, const char* what)
{
    if (!value) throw std::runtime_error(what);
}

// The pin always targets the fixture or its own temporary copy. No external
// program is ever chosen and the Dock must never launch either binary.
std::string profileBytes(bool grouped, fs::path& cleanup)
{
    wchar_t module[1024]{};
    DWORD size = ARRAYSIZE(module);
    require(QueryFullProcessImageNameW(GetCurrentProcess(), 0, module, &size) && size, "missing fixture path");
    auto target = fs::path(module).lexically_normal();
    if (grouped) {
        // CTest puts the fixture in build/Release. A launcher in build/
        // must own the three plain windows via the real Rust policy.
        const auto root = target.parent_path().parent_path();
        require(fs::equivalent(root, fs::current_path()), "unexpected fixture root");
        const auto launcher = root / (L"FixtureLauncher-" + std::to_wstring(GetCurrentProcessId()) + L".exe");
        require(fs::copy_file(target, launcher), "could not stage a local launcher");
        cleanup = launcher;
        target = launcher;
    }
    const auto bytes = target.u8string();
    const std::string_view exe(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    std::string record;
    const std::string_view model = grouped ? "" : "Vitra.Fixture.Cycle";
    for (const auto field : std::array<std::string_view, 7>{"16", "Cycle", exe, exe, "", "", model}) {
        record.append(field);
        record.push_back('\0');
    }
    return dock_fixture::profileData(std::move(record));
}

struct Profile {
    fs::path launcher;
    ~Profile() { if (!launcher.empty()) DeleteFileW(launcher.c_str()); }
};

struct Child {
    PROCESS_INFORMATION info{};
    ~Child()
    {
        if (!info.hProcess) return;
        if (WaitForSingleObject(info.hProcess, 0) == WAIT_TIMEOUT) {
            TerminateProcess(info.hProcess, 1);
            WaitForSingleObject(info.hProcess, 2000);
        }
        CloseHandle(info.hThread);
        CloseHandle(info.hProcess);
    }

    HWND visible(const wchar_t* type) const
    {
        HWND hwnd{};
        while ((hwnd = FindWindowExW(nullptr, hwnd, type, nullptr))) {
            DWORD pid{};
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid == info.dwProcessId && IsWindowVisible(hwnd)) return hwnd;
        }
        return nullptr;
    }

    template<class Predicate>
    void wait(Predicate ready, const char* what) const
    {
        // Allow the 5s fallback scan plus the controller round trip when
        // the virtual desktop publishes a window after its creation event.
        const auto deadline = GetTickCount64() + 8000;
        for (;;) {
            // The controlled app must process cross-thread activation messages.
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
            if (ready()) return;
            require(GetTickCount64() < deadline, what);
            require(MsgWaitForMultipleObjects(1, &info.hProcess, FALSE, 15, QS_ALLINPUT) != WAIT_OBJECT_0,
                    "synthetic Dock exited early");
        }
    }
};

void post(HWND window, UINT msg, WPARAM w, LPARAM l)
{
    require(PostMessageW(window, msg, w, l) != FALSE, "could not queue fixture message");
}

// One primary process, its real presentation channel, two successive
// satellite processes and a synthetic, one-frame-per-source desktop.
struct PresentationCycle {
    const Child& dock;
    HWND panel;
    const vitra::dock::display_replay::Timeline timeline{panel};
    HWND cancelled{};
    UINT_PTR firstEpoch{}, frozenReads{};

    UINT_PTR value(PCWSTR name) const { return reinterpret_cast<UINT_PTR>(GetPropW(panel, name)); }
    void mark(PCWSTR name, UINT_PTR n = 1) const
    {
        require(SetPropW(panel, name, reinterpret_cast<HANDLE>(n)), "could not mark presentation fixture");
    }
    void key(WPARAM button) const { post(panel, WM_KEYDOWN, button, 0); }
    bool glass() const { return dock.visible(L"VitraDockSurface") != nullptr; }
    bool retired() const
    {
        DWORD affinity{};
        return value(L"TestJoined") && value(L"TestJoined") == value(L"TestCaptureEpoch") &&
               !value(L"TestLiveEpoch") && !glass() &&
               (!GetWindowDisplayAffinity(panel, &affinity) || affinity == WDA_NONE);
    }
    bool report(unsigned stopped, unsigned total, unsigned satellites) const
    {
        return value(L"TestPresentationTotal") == total && value(L"TestPresentationStopped") == stopped &&
               value(L"TestSatelliteReady") == satellites;
    }
    template<class Predicate>
    void wait(Predicate ready, const char* reason) const
    {
        try {
            dock.wait([&] {
                if (cancelled) require(IsIconic(cancelled), "cancelled Genie intent reactivated its target");
                if (frozenReads)
                    require(!glass() && !value(L"TestLiveEpoch") && value(L"TestFrameReads") == frozenReads,
                            "old desktop returned before a fresh frame");
                return ready();
            }, reason);
        } catch (...) {
            std::fprintf(stderr, "cycle F4: stopped=%zu/%zu ready=%zu round=%zu stale=%zu "
                         "epoch=%zu joined=%zu prompts=%zu sources=%zu frames=%zu surface=%d\n",
                         value(L"TestPresentationStopped"), value(L"TestPresentationTotal"),
                         value(L"TestSatelliteReady"), value(L"TestSatelliteRound"), value(L"TestStaleReceipt"),
                         value(L"TestCaptureEpoch"), value(L"TestJoined"), value(L"TestConsentRequests"),
                         value(L"TestStaticSources"), value(L"TestFrameReads"), glass());
            throw;
        }
    }

    void arm(HWND window)
    {
        require(!value(L"TestConsentRequests") && !glass(), "cycle should start solid");
        // Get a real completed round to replay. Its identifier is unrelated
        // to the desktop epoch and survives only in the controller.
        cancelled = window;
        key(VK_F4);
        wait([&] { return !dock.visible(L"VitraWindowEffects") && report(2, 2, 1) &&
                          value(L"TestSatelliteRound") && retired(); },
             "no initial presentation receipt");
        const auto previous = value(L"TestSatelliteRound");
        key(VK_F4);
        wait([&] { return report(0, 0, 1) && !value(L"TestSatelliteRound") && retired(); },
             "initial presentation was not released");
        require(timeline.inject(LONG(previous)) && timeline.holdReceipt(), "cannot gate the satellite receipt");
        key(VK_F5);
        wait([&] {
            return glass() && value(L"TestConsentRequests") == 1 && value(L"TestFrameReads") == 1 &&
                   value(L"TestStaticSources") == 1 && !value(L"TestJoined") && value(L"TestLiveEpoch") &&
                   value(L"TestLiveEpoch") == value(L"TestCaptureEpoch");
        }, "missing first synthetic glass frame");
        firstEpoch = value(L"TestCaptureEpoch");
    }

    void unplug() const
    {
        mark(L"TestSatelliteOffline");
        post(panel, WM_DISPLAYCHANGE, 0, 0);
        wait([&] { return report(1, 1, 0) && retired(); }, "satellite was not reaped during F4");
        // Its process has exited. The next report must come from a new
        // channel even though the presentation round itself is unchanged.
        RemovePropW(panel, L"TestSatelliteRound");
        RemovePropW(panel, L"TestStaleReceipt");
    }

    UINT_PTR staleReceipt(unsigned confirmed) const
    {
        wait([&] {
            const auto current = value(L"TestSatelliteRound");
            return current > UINT_PTR(timeline.injected()) && value(L"TestStaleReceipt") == current &&
                   report(confirmed, 2, 1) && retired();
        }, "missing stale receipt or incorrect stop count");
        const auto current = value(L"TestSatelliteRound");
        const auto poll = value(L"TestPresentationPoll");
        wait([&] { return value(L"TestPresentationPoll") > poll; }, "presentation polling stalled");
        require(report(confirmed, 2, 1) && value(L"TestSatelliteRound") == current,
                "old receipt changed the count on the next poll");
        return current;
    }

    void replayFrame() const
    {
        RemovePropW(panel, L"TestOldFrameRejected");
        DWORD_PTR result{};
        require(SendMessageTimeoutW(panel, vitra::DesktopSession::changed, firstEpoch, 0,
                                    SMTO_ABORTIFHUNG, 3000, &result) &&
                value(L"TestOldFrameRejected") == firstEpoch, "old frame event was not rejected");
    }

    void interrupt()
    {
        key(VK_F4);
        wait([&] {
            return !dock.visible(L"VitraWindowEffects") && value(L"TestCaptureEpoch") > firstEpoch && retired();
        }, "F4 did not cancel the restore and retire capture");
        frozenReads = value(L"TestFrameReads");
        require(frozenReads == 1, "unexpected synthetic desktop reads");
        const auto round = staleReceipt(1);
        unplug();
        require(RemovePropW(panel, L"TestSatelliteOffline"), "satellite already online");
        post(panel, WM_DISPLAYCHANGE, 0, 0);
        require(staleReceipt(1) == round, "replug lost the active F4 round");
        replayFrame();
        timeline.releaseReceipt();
        wait([&] { return !value(L"TestStaleReceipt") && report(2, 2, 1) && retired(); },
             "current satellite receipt not counted");
        // Delay fresh replies again. Poll before the child can repair a
        // regressed confirmation, just as in the standalone R5 replay.
        require(timeline.holdReceipt() && staleReceipt(2) == round, "late replay lost an accepted receipt");
        timeline.clearInjection();
        timeline.releaseReceipt();
        std::puts("Dock R5: held old acknowledgements before and after replug, confirmed count stayed 2/2");
        unplug();
        key(VK_F4);
        wait([&] { return report(0, 0, 0) && retired(); }, "presentation did not exit solid");
        replayFrame();
        require(value(L"TestConsentRequests") == 1, "presentation requested capture without F5");

        // A new grant with a missing first frame is the most dangerous time
        // to see a delayed successful present from the *previous* worker.
        const auto released = value(L"TestCaptureEpoch");
        mark(L"TestSuppressSeed");
        key(VK_F5);
        wait([&] {
            return value(L"TestConsentRequests") == 2 && value(L"TestStaticSources") == 2 &&
                   value(L"TestCaptureEpoch") > released && !value(L"TestJoined");
        }, "silent capture source did not start");
        const auto silent = value(L"TestCaptureEpoch");
        replayFrame();
        wait([&] { return value(L"TestCaptureEpoch") > silent && retired(); },
             "missing first frame did not time out solid");
        require(RemovePropW(panel, L"TestSuppressSeed") && value(L"TestConsentRequests") == 2 &&
                value(L"TestStaticSources") == 2, "silent worker retried or recovered without a new grant");
        frozenReads = 0;
        key(VK_F5);
        wait([&] {
            return glass() && value(L"TestConsentRequests") == 3 && value(L"TestStaticSources") == 3 &&
                   value(L"TestFrameReads") == 2 && !value(L"TestJoined") && value(L"TestLiveEpoch") > silent &&
                   value(L"TestLiveEpoch") == value(L"TestCaptureEpoch");
        }, "a fresh frame did not restore glass after new consent");
        key(VK_F4);
        wait([&] { return report(1, 1, 0) && retired(); }, "final presentation did not retire capture");
        require(!dock.visible(L"VitraWindowEffects"), "presentation resurrected the cancelled flight");
        std::puts("Dock F4: Genie restore cancelled, replug inherited stop, stale receipts and old frame "
                  "events rejected, missing seed stayed solid, fresh consent and frame passed");
    }
};

// Keep a foreground window of this controller alive between the two Dock
// processes. It is destroyed before the next Dock can enumerate windows.
struct FocusHandoff {
    HWND window{};
    ~FocusHandoff() { if (window) DestroyWindow(window); }
};

void exercise(const wchar_t* executable, bool grouped, FocusHandoff& handoff)
{
    require(fs::path(executable).filename() == L"VitraDockSynthetic.exe", "unexpected test executable");
    const auto tag = L"cycle-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    const auto directory = fs::current_path() / tag;
    require(fs::create_directory(directory), "could not isolate settings");
    Profile cleanup;
    require(SetEnvironmentVariableW(L"LOCALAPPDATA", directory.c_str()) && fs::create_directory(directory / L"Vitra"),
            "could not prepare isolated profile");
    const auto file = directory / L"Vitra" / L"dock-v1.txt";
    const auto profile = profileBytes(grouped, cleanup.launcher);
    {
        std::ofstream out(file, std::ios::binary);
        out << profile;
        out.close();
        require(out.good(), "could not seed profile");
    }

    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"VitraDockCycleFixture";
    require(RegisterClassW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS, "fixture class");
    struct Fixture {
        std::array<HWND, 33> handles{};
        ~Fixture() {
            for (auto hwnd : handles) if (IsWindow(hwnd)) {
                dock_fixture::setModel(hwnd, {});
                DestroyWindow(hwnd);
            }
        }
    } group;
    auto& windows = group.handles;
    const auto retire = [&](HWND target) {
        const auto slot = std::find(windows.begin(), windows.end(), target);
        require(target && slot != windows.end() && (grouped || dock_fixture::setModel(target, {})) &&
                DestroyWindow(target), "could not retire controlled fixture");
        *slot = nullptr;
    };
    const auto createWindow = [&](int i, const wchar_t* caption = nullptr) {
        auto& window = windows[i];
        const wchar_t title[]{L'V', wchar_t(L'A' + i % 3), 0};
        window = CreateWindowExW(WS_EX_APPWINDOW, wc.lpszClassName, caption ? caption : title, WS_OVERLAPPEDWINDOW,
            40 + i % 8 * 42, 50 + i % 6 * 36, 260, 150, nullptr, nullptr, wc.hInstance, nullptr);
        require(window != nullptr, "fixture window");
        if (!grouped)
            require(dock_fixture::setModel(window, L"Vitra.Fixture.Cycle"), "could not mark test group");
        // CTest may pass SW_HIDE in STARTUPINFO, overriding the first
        // ShowWindow call. Explicitly show each controlled top-level window.
        require(SetWindowPos(window, HWND_TOP, 0, 0, 0, 0,
                             SWP_SHOWWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE) &&
                IsWindowVisible(window), "fixture window hidden");
    };
    for (int i = 0; i != 3; ++i) createWindow(i);
    const auto first = windows[0];
    const auto initialFocus = SetForegroundWindow(first);
    if (handoff.window) {
        // Both windows belong to this UI thread. Do not leave a gap with
        // no active fixture, or count the old window in the new group.
        if (GetForegroundWindow() != first)
            std::fprintf(stderr, "cycle: handoff accepted=%d previousActive=%d currentActive=%d\n",
                         !!initialFocus, GetForegroundWindow() == handoff.window, GetActiveWindow() == first);
        require(GetForegroundWindow() == first, "second fixture did not inherit foreground");
        require(DestroyWindow(handoff.window), "could not retire foreground handoff");
        handoff.window = nullptr;
    }

    Child dock;
    STARTUPINFOW start{sizeof(start)};
    std::wstring command = L"\"" + std::wstring(executable) + L"\" --solid";
    // Only the first synthetic host and its descendants run the display
    // replay. The grouping and launcher checks retain their solid profile.
    require(SetEnvironmentVariableW(L"VITRA_TEST_DISPLAY_PAIR", grouped ? nullptr : L"1") &&
            SetEnvironmentVariableW(L"VITRA_TEST_TRAY", grouped ? L"1" : nullptr) &&
            SetEnvironmentVariableW(L"VITRA_SYNTHETIC_RECOVERY", grouped ? nullptr : L"1") &&
            SetEnvironmentVariableW(L"VITRA_TEST_ALLOW_REVEAL", grouped ? nullptr : L"2") &&
            SetEnvironmentVariableW(L"VITRA_TEST_STATIC_EDGE", grouped ? nullptr : L"1"),
            "could not isolate synthetic capture");
    require(CreateProcessW(executable, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                           &start, &dock.info), "synthetic Dock startup");
    HWND panel{};
    dock.wait([&] { return (panel = dock.visible(L"VitraDockPanel")) && dock.visible(L"VitraDockArt"); },
              "missing Dock layers");

    // This synthetic-only marker is absent unless the first tile is our
    // protected pin, active, with a valid cycle token and the given count.
    const auto token = [&](unsigned count) {
        const auto marker = reinterpret_cast<UINT_PTR>(GetPropW(panel, L"TestCycleReady"));
        return (marker & 255) == count ? marker >> 8 : UINT_PTR{};
    };
    const auto waitForeground = [&](HWND target, const char* reason) {
        try {
            dock.wait([&] { return GetForegroundWindow() == target && !IsIconic(target); }, reason);
        } catch (...) {
            const auto front = GetForegroundWindow();
            DWORD pid{};
            if (front) GetWindowThreadProcessId(front, &pid);
            std::fprintf(stderr, "cycle: grouped=%d initialFocus=%d controllerActive=%d dockActive=%d "
                         "targetActive=%d visible=%d iconic=%d\n", grouped, !!initialFocus,
                         pid == GetCurrentProcessId(), pid == dock.info.dwProcessId, GetActiveWindow() == target,
                         !!IsWindowVisible(target), !!IsIconic(target));
            throw;
        }
    };
    SetForegroundWindow(first);
    waitForeground(first, "fixture did not obtain foreground");
    dock.wait([&] { return GetPropW(panel, L"TestCyclePin") != nullptr; }, "fixture pin was not restored");
    // The property stores count + 1, since a count of zero is valid.
    const auto observed = [&] {
        const auto marker = reinterpret_cast<INT_PTR>(GetPropW(panel, L"TestCyclePin"));
        return marker ? int(marker - 1) : -1;
    };
    try {
        dock.wait([&] { return observed() == 3; }, "fixture pin did not match three windows");
    } catch (...) {
        std::fprintf(stderr, "cycle: fixture match count=%d\n", observed());
        for (auto hwnd : windows) {
            DWORD cloaked{};
            DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
            std::fprintf(stderr, "fixture visible=%d iconic=%d cloaked=%lu\n",
                         !!IsWindowVisible(hwnd), !!IsIconic(hwnd), cloaked);
        }
        throw;
    }
    dock.wait([&] { return GetForegroundWindow() == first && token(3); }, "no active three-window cycle token");
    RECT bounds{};
    require(GetClientRect(panel, &bounds) && bounds.bottom > 0, "invalid Dock geometry");
    const auto point = MAKELPARAM(MulDiv(47, bounds.bottom, 80), bounds.bottom / 2);
    unsigned clicks{};
    const auto click = [&](unsigned count) {
        ++clicks;
        const auto before = GetForegroundWindow();
        const auto old = token(count);
        require(old && before && std::find(windows.begin(), windows.end(), before) != windows.end(),
                "refusing to click outside fixture");
        require(AllowSetForegroundWindow(dock.info.dwProcessId), "failed fixture focus grant");
        post(panel, WM_MOUSEACTIVATE, reinterpret_cast<WPARAM>(panel), MAKELPARAM(HTCLIENT, WM_LBUTTONDOWN));
        post(panel, WM_LBUTTONDOWN, MK_LBUTTON, point);
        post(panel, WM_LBUTTONUP, 0, point);
        HWND next{};
        try {
            dock.wait([&] {
                next = GetForegroundWindow();
                return next && next != before && std::find(windows.begin(), windows.end(), next) != windows.end();
            }, "foreground did not advance");
            dock.wait([&] { return token(count) && token(count) != old; }, "cycle token did not advance");
        } catch (...) {
            DWORD_PTR result{};
            const bool pumping = SendMessageTimeoutW(panel, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 1000, &result) != 0;
            std::fprintf(stderr, "cycle: visible=%d iconic=%d foregroundStillTarget=%d\n",
                         !!IsWindowVisible(panel), !!IsIconic(panel), GetForegroundWindow() == next);
            std::fprintf(stderr, "cycle click=%u foregroundChanged=%d panelActive=%d pumping=%d menu=%d observed=%d tokenChanged=%d\n",
                clicks, next != before, next == panel, pumping, !!dock.visible(L"VitraDockMenu"),
                observed(), token(count) != old);
            throw;
        }
        require(!dock.visible(L"VitraDockMenu"), "primary click opened the menu");
        return next;
    };

    // Let the first scan choose its order. Changes in Z-order must not make
    // the next click select the previous window again, starving the third.
    const auto second = click(3);
    const auto third = click(3);
    require(third != first && click(3) == first, "cycle did not visit all three windows");
    retire(second);
    dock.wait([&] { return GetForegroundWindow() == first && token(2); }, "closed window retained in ring");
    require(click(2) == third && click(2) == first, "cycle did not skip closed window");

    require(AllowSetForegroundWindow(dock.info.dwProcessId), "failed menu focus grant");
    post(panel, WM_RBUTTONUP, 0, point);
    HWND menu{};
    const auto menuCaptured = [&] {
        if (!menu || GetWindow(menu, GW_OWNER) != panel) return false;
        const auto thread = GetWindowThreadProcessId(menu, nullptr);
        GUITHREADINFO info{sizeof(info)};
        return thread && GetGUIThreadInfo(thread, &info) && info.hwndCapture == menu;
    };
    dock.wait([&] {
        menu = dock.visible(L"VitraDockMenu");
        return menuCaptured();
    }, "secondary click lost the window chooser");
    post(menu, WM_KEYDOWN, VK_ESCAPE, 0);
    dock.wait([&] { return !IsWindowVisible(menu); }, "chooser did not close");
    const auto key = [&](WPARAM code) { post(panel, WM_KEYDOWN, code, 0); };
    const auto popup = [&] { return dock.visible(L"VitraWindowEffects"); };
    HWND keepFocus{};
    if (!grouped) {
        // Only VitraDockSynthetic's link-time preference honors this flag.
        // Do not change the runner's system animation or cursor settings.
        DWORD_PTR result{};
        require(SetPropW(panel, L"TestPerfEnabled", panel) &&
                SendMessageTimeoutW(panel, WM_SETTINGCHANGE, SPI_SETCLIENTAREAANIMATION, 0,
                                    SMTO_ABORTIFHUNG, 3000, &result), "test motion preference");
        const auto minimize = [&](HWND only = nullptr) {
            post(panel, WM_RBUTTONUP, 0, point);
            dock.wait([&] { return IsWindowVisible(menu); }, "missing minimize menu");
            // Move past all titles to the first minimize command.
            post(menu, WM_KEYDOWN, VK_HOME, 0);
            for (int i = 0; i < (only ? 1 : 2); ++i) post(menu, WM_KEYDOWN, VK_DOWN, 0);
            post(menu, WM_KEYDOWN, VK_RETURN, 0);
            if (only) {
                dock.wait([&] { return IsIconic(only); }, "single window did not minimize");
                return only;
            }
            dock.wait([&] { return IsIconic(first) || IsIconic(third); }, "menu did not minimize");
            return IsIconic(first) ? first : third;
        };
        const auto minimized = minimize();
        if (popup()) {
            const auto startAt = GetTickCount64();
            dock.wait([&] { return GetTickCount64() - startAt >= 80; }, "flight did not advance");
            require(popup() != nullptr, "motion lost before reversal");
            key(VK_HOME);
            key(VK_RETURN);
            dock.wait([&] { return !popup() && !IsIconic(minimized); }, "same-slot restore failed");

            // Leave exactly one target so the next Enter exercises the
            // regular application activation path, with no pending reversal.
            const auto other = minimized == first ? third : first;
            retire(other);
            dock.wait([&] { return observed() == 1; }, "single-window group did not settle");
            minimize(minimized);
            require(popup() != nullptr, "missing complete minimize flight");
            dock.wait([&] { return !popup() && IsIconic(minimized); }, "minimize did not finish");
            const auto startRestore = [&] {
                key(VK_HOME);
                key(VK_RETURN);
                dock.wait([&] {
                    const auto flight = popup();
                    BYTE alpha{};
                    return flight && IsIconic(minimized) &&
                           GetLayeredWindowAttributes(flight, nullptr, &alpha, nullptr) && alpha;
                }, "independent restore missing a visible frame before activation");
            };
            startRestore();
            dock.wait([&] { return !popup() && !IsIconic(minimized); }, "independent restore did not land");
            std::puts("Dock Genie: completed minimize, independent visual restore and real window landing passed");

            minimize(minimized);
            require(popup() != nullptr, "missing flight before presentation");
            PresentationCycle presentation{dock, panel};
            presentation.arm(minimized);
            startRestore();
            presentation.interrupt();
            std::puts("Dock Genie: real menu, keyboard reversal, exact window restore and F4 passed");
            // F4 correctly leaves the sole fixture minimized. A new explicit
            // command can restore it without restarting any animation.
            key(VK_HOME);
            key(VK_RETURN);
            waitForeground(minimized, "explicit restore did not return foreground to the controller");
            require(!popup(), "presentation restarted the Genie overlay");
            keepFocus = minimized;
        } else {
            require(!GetEnvironmentVariableW(L"GITHUB_ACTIONS", nullptr, 0),
                    "Windows Actions requires the real DWM Genie and presentation replay");
            PresentationCycle presentation{dock, panel};
            key(VK_F4);
            presentation.wait([&] { return presentation.report(2, 2, 1) && presentation.retired(); },
                              "fallback presentation did not settle");
            presentation.unplug();
            std::puts("Dock Genie: DWM animation unavailable, system minimize only");
        }
    }
    if (grouped) {
        using Editor = vitra::MaterialEditor;
        const auto send = [](HWND target, UINT id, WPARAM w, LPARAM l) {
            DWORD_PTR result{};
            require(SendMessageTimeoutW(target, id, w, l, SMTO_ABORTIFHUNG, 3000, &result) != 0,
                    "Dock control message timed out");
            return result;
        };
        HWND editor{};
        post(panel, WM_KEYDOWN, VK_F2, 0);
        dock.wait([&] {
            editor = dock.visible(Editor::className);
            return editor && IsWindowVisible(GetDlgItem(editor, Editor::Titles));
        }, "missing multi-window interaction settings");
        post(GetDlgItem(editor, Editor::Titles), BM_CLICK, 0, 0);
        post(GetDlgItem(editor, Editor::Apply), BM_CLICK, 0, 0);
        dock.wait([&] {
            return !IsWindowVisible(editor) && fs::exists(directory / L"Vitra" / L"dock-materials.json");
        }, "click-list setting not saved");
        post(panel, WM_LBUTTONDOWN, MK_LBUTTON, point);
        post(panel, WM_LBUTTONUP, 0, point);
        dock.wait([&] { return dock.visible(L"VitraDockMenu") == menu; },
                  "list preference still cycled windows on primary click");
        post(menu, WM_KEYDOWN, VK_ESCAPE, 0);
        dock.wait([&] { return !IsWindowVisible(menu); }, "primary chooser did not close");
        std::puts("Dock click policy: changed cycle to title list without capture");
        key(VK_F2);
        dock.wait([&] {
            editor = dock.visible(Editor::className);
            return editor && IsWindowVisible(GetDlgItem(editor, Editor::Thumbnails));
        }, "missing thumbnail preference");
        const auto thumbnails = GetDlgItem(editor, Editor::Thumbnails);
        send(thumbnails, BM_CLICK, 0, 0);
        require(send(thumbnails, BM_GETCHECK, 0, 0) == BST_CHECKED, "thumbnail preference not selected");
        post(GetDlgItem(editor, Editor::Apply), BM_CLICK, 0, 0);
        dock.wait([&] { return !IsWindowVisible(editor); }, "thumbnail preference not saved");
        {
            std::ifstream settings(directory / L"Vitra" / L"dock-materials.json", std::ios::binary);
            const std::string saved{std::istreambuf_iterator<char>(settings), std::istreambuf_iterator<char>()};
            require(saved.find("\"window_behavior\": 2") != saved.npos, "thumbnail preference not committed");
        }

        // Wait for each boundary so the fifth and last fixture have known
        // token order even though titles repeat and foreground order changes.
        const auto append = [&](int from, int through) {
            for (int i = from; i <= through; ++i) createWindow(i);
            dock.wait([&] { return observed() == through; }, "preview count did not settle");
        };
        append(3, 4);
        append(5, 5);
        unsigned popups{}, captions{};
        const auto position = [&](const wchar_t* value, std::wstring_view detail = {}) {
            wchar_t name[96]{};
            const auto current = popup();
            if (!current) return false;
            ++popups;
            // This is a captionless WS_POPUP in another process. Request its
            // accessible name directly. A refresh can retire it mid-read.
            DWORD_PTR length{};
            if (!SendMessageTimeoutW(current, WM_GETTEXT, ARRAYSIZE(name), reinterpret_cast<LPARAM>(name),
                                     SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 500, &length) || !length) return false;
            ++captions;
            const std::wstring_view description(name);
            return description.ends_with(value) && description.find(detail) != description.npos;
        };
        // A click can leave the first tile hot while the title chooser and
        // settings are open. A move inside that same tile is not an entry.
        // Deliver an actual leave -> enter pair without moving the OS cursor.
        require(SetPropW(panel, L"TestPerfEnabled", panel) && SetPropW(panel, L"TestPreviewTrace", panel),
                "enable hover fixture");
        const auto trace = [&](const char* event) {
            const auto value = [&](const wchar_t* key) {
                return int(reinterpret_cast<INT_PTR>(GetPropW(panel, key))) - 2;
            };
            std::printf("%s: group=%d mode=%d hit=%d armed=%d leave=%d cancel=%d timer=%d scan=%d "
                        "snapshot=%d shown=%d popupReads=%u captionReads=%u (-2 absent)\n", event, observed(),
                        value(L"TestPreviewBehavior"), value(L"TestPreviewHit"), value(L"TestPreviewArm"),
                        value(L"TestPreviewLeave"), value(L"TestPreviewCancel"), value(L"TestPreviewTimer"),
                        value(L"TestPreviewScan"), value(L"TestPreviewSnapshot"), value(L"TestPreviewShown"),
                        popups, captions);
        };
        send(panel, WM_MOUSELEAVE, 0, 0);
        send(panel, WM_MOUSEMOVE, 0, point);
        const auto deadline = GetTickCount64() + 3000;
        bool hoverPassed{};
        dock.wait([&] {
            // The real runner cursor may cross a card after the popup opens.
            // Check group size here. Keyboard focus has separate assertions.
            hoverPassed = position(L"/5");
            return hoverPassed || GetTickCount64() >= deadline;
        }, "hover check stalled");
        trace("Dock hover");
        post(panel, WM_MOUSELEAVE, 0, 0);
        key(VK_ESCAPE);
        dock.wait([&] { return !popup(); }, "hover dismissal");
        RemovePropW(panel, L"TestPerfEnabled");
        const auto open = [&] {
            key(VK_UP);
            dock.wait([&] { return popup() || IsWindowVisible(menu); }, "missing keyboard preview");
            return popup() != nullptr;
        };
        key(VK_HOME);
        const auto keyboardOpened = open();
        trace("Dock keyboard");
        RemovePropW(panel, L"TestPreviewTrace");
        if (keyboardOpened) {
            dock.wait([&] { return position(L"1/5"); }, "keyboard focus did not start at first card");
            key(VK_NEXT);
            key(VK_ESCAPE);
            dock.wait([&] { return !popup(); }, "Escape left stale preview");
            require(open(), "Escape lost source icon focus");
            for (int i = 0; i < 4; ++i) key(VK_RIGHT);
            key(VK_RETURN);
            dock.wait([&] { return !popup() && GetForegroundWindow() == windows[5]; }, "fifth window unreachable");

            // A replacement takes the same title and screen coordinates but
            // always gets a new token. Wait for both catalog publications.
            const auto replaceFocused = [&](int index, int total) {
                wchar_t caption[32]{};
                require(GetWindowTextW(windows[index], caption, ARRAYSIZE(caption)) > 0, "fixture title");
                const auto old = popup();
                require(old != nullptr, "missing picker before retiring focused fixture");
                retire(windows[index]);
                const auto guarded = [&](int count) {
                    const auto nearest = std::to_wstring(std::min(index, total - 1)) + L"/" + std::to_wstring(count);
                    return position(L"请重新选择", nearest);
                };
                dock.wait([&] {
                    return observed() == total - 1 && popup() != old && guarded(total - 1);
                }, "closed target remained selectable");
                if (index == total) {
                    send(panel, WM_KEYDOWN, VK_END, 0);
                    require(guarded(total - 1), "stationary End cleared the reselect guard");
                }
                const auto afterClose = popup();
                createWindow(index, caption);
                dock.wait([&] {
                    return observed() == total && popup() != afterClose && guarded(total);
                }, "replacement lost the reselect guard");
                const auto refreshed = popup();
                key(VK_RETURN);
                // A real selection dismisses the picker and blocks further
                // navigation. The same picker must acknowledge our next keys.
                key(VK_HOME);
                key(VK_END);
                const auto last = std::to_wstring(total) + L"/" + std::to_wstring(total);
                dock.wait([&] { return popup() == refreshed && position(last.c_str()); },
                          "stale Enter consumed the picker");
                require(GetForegroundWindow() != windows[index], "stale focus selected replacement");
            };

            // Establish token order independently of EnumWindows Z order.
            // Keep window 5 in front as a witness to any unintended switch.
            append(6, 6);
            append(7, 7);
            append(8, 12);
            require(AllowSetForegroundWindow(dock.info.dwProcessId), "grant second-page switch");
            key(VK_HOME);
            require(open(), "missing twelve-window preview");
            const auto sixth = [&] {
                key(VK_HOME);
                key(VK_NEXT);
                key(VK_RIGHT);
                dock.wait([&] { return position(L"6/12"); }, "second-page target unreachable");
            };
            sixth();
            const auto sameCard = [&](HWND original, const wchar_t* title, const wchar_t* slot) {
                return popup() == original && position(slot) &&
                       dock_fixture::previewName(panel, original, dock.info.dwProcessId, title, slot) &&
                       popup() == original;
            };
            const auto beforeRename = popup();
            // Observe a real metadata refresh before testing focus. Both
            // cards get the same new caption, but retain distinct tokens.
            constexpr wchar_t duplicate[] = L"Renamed neighbors";
            require(SetWindowTextW(windows[7], duplicate) && SetWindowTextW(windows[6], duplicate),
                    "duplicate neighboring title");
            dock.wait([&] { return sameCard(beforeRename, duplicate, L"6/12"); },
                      "second-page rename lost focus, popup or accessible title");
            key(VK_RIGHT);
            dock.wait([&] { return sameCard(beforeRename, duplicate, L"7/12"); },
                      "sibling caption did not refresh in place");
            key(VK_LEFT);
            dock.wait([&] { return sameCard(beforeRename, duplicate, L"6/12"); },
                      "return to second-page target failed");
            std::puts("Dock preview: 6/12 and 7/12 retained one popup with duplicate refreshed MSAA names");
            replaceFocused(6, 12);
            require(GetForegroundWindow() == windows[5], "stale Enter switched to another card");

            // Window 7 moved into the vacated sixth slot. A fresh selection
            // must resolve its enabled modal, never the disabled owner or
            // the new same-title window at the original screen position.
            sixth();
            const auto owner = windows[7];
            EnableWindow(owner, FALSE);
            dock.wait([&] { return position(L"6/12", L"暂不可切换"); }, "disabled owner not announced");
            const auto disabledPicker = popup();
            key(VK_RETURN);
            key(VK_RIGHT);
            dock.wait([&] { return popup() == disabledPicker && position(L"7/12"); },
                      "disabled selection consumed the picker");
            require(GetForegroundWindow() == windows[5], "disabled owner redirected the switch");
            key(VK_LEFT);
            dock.wait([&] { return position(L"6/12", L"暂不可切换"); }, "disabled owner lost its slot");

            const auto modal = CreateWindowExW(0, wc.lpszClassName, L"Vitra cycle dialog",
                WS_POPUP | WS_CAPTION, 60, 60, 200, 96, owner, nullptr, wc.hInstance, nullptr);
            require(modal != nullptr, "create owned dialog");
            ShowWindow(modal, SW_SHOWNOACTIVATE);
            dock.wait([&] {
                DWORD cloaked{};
                return GetWindow(owner, GW_ENABLEDPOPUP) == modal && IsWindowVisible(modal) &&
                       SUCCEEDED(DwmGetWindowAttribute(modal, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
                       !cloaked && position(L"6/12", L"有对话框");
            }, "owned dialog not ready for explicit selection");
            require(GetForegroundWindow() == windows[5], "dialog took focus before explicit selection");
            require(AllowSetForegroundWindow(dock.info.dwProcessId), "grant modal switch");
            key(VK_RETURN);
            dock.wait([&] { return !popup() && GetForegroundWindow() == modal; },
                      "second-page selection missed the enabled modal");
            EnableWindow(owner, TRUE);
            SetForegroundWindow(windows[5]);
            dock.wait([&] { return GetForegroundWindow() == windows[5]; }, "return from modal selection");
            require(DestroyWindow(modal), "close owned dialog");
            std::puts("Dock preview: 12 windows, second-page focus, same-title substitution, disabled and modal switch passed");

            append(13, 31);
            append(32, 32);
            require(AllowSetForegroundWindow(dock.info.dwProcessId), "grant preview switch");
            key(VK_HOME);
            require(open(), "large preview list missing");
            key(VK_END);
            key(VK_SPACE);
            dock.wait([&] { return !popup() && GetForegroundWindow() == windows[32]; }, "last window unreachable");
            require(AllowSetForegroundWindow(dock.info.dwProcessId), "grant refresh check");
            key(VK_HOME);
            require(open(), "refresh preview missing");
            key(VK_END);
            dock.wait([&] { return position(L"32/32"); }, "last preview did not take keyboard focus");
            const auto priorTitle = popup();
            require(SetWindowTextW(windows[32], L"Renamed"), "rename fixture");
            dock.wait([&] { return sameCard(priorTitle, L"Renamed", L"32/32"); },
                      "rename replaced popup, lost keyboard focus or failed to update the private MSAA caption");
            std::puts("Dock preview: rename retained popup, 32/32 focus and updated MSAA name");
            replaceFocused(32, 32);
            key(VK_ESCAPE);
            dock.wait([&] { return !popup(); }, "stale picker remained");
            std::puts("Dock preview: 5th, 32nd, Escape, title changes and same-position replacement passed");
        } else {
            post(menu, WM_KEYDOWN, VK_ESCAPE, 0);
            dock.wait([&] { return !IsWindowVisible(menu); }, "title fallback did not close");
            std::puts("Dock preview: DWM exclusion unavailable, title menu only");
        }
        // Exercise the registered Rust callbacks via the actual app panel.
        // Only enter a display answer after verifying every launch tile is hidden.
        key(VK_F6);
        HWND launcher{}, query{};
        dock.wait([&] {
            launcher = dock.visible(L"VitraDockLauncher");
            return launcher && (query = GetDlgItem(launcher, 101)) && IsWindowVisible(query);
        }, "F6 did not open the launcher");
        const auto set = [&](const wchar_t* text) {
            require(send(query, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(text)) != 0, "query input failed");
        };
        const auto caption = [&](HWND target) {
            wchar_t buffer[128]{};
            send(target, WM_GETTEXT, ARRAYSIZE(buffer), reinterpret_cast<LPARAM>(buffer));
            return std::wstring(buffer);
        };
        const auto firstTile = GetDlgItem(launcher, 110);
        set(L"=1+2");
        require(caption(launcher) == L"琉境 · 计算结果　3" && !IsWindowVisible(firstTile),
                "arithmetic reply missing or launch tile visible");
        send(query, WM_KEYDOWN, VK_RETURN, 0);
        require(IsWindowVisible(launcher), "answer triggered a launch");
        set(L"1 小时转分钟");
        require(caption(launcher) == L"琉境 · 换算结果　60 分钟" && !IsWindowVisible(firstTile),
                "unit conversion reply missing");
        set(L"jsq");
        require(caption(launcher) == L"琉境 · 启动台" && IsWindowVisible(firstTile) &&
                caption(firstTile) == L"计算器", "Rust alias or ordinary title not restored");
        post(query, WM_KEYDOWN, VK_ESCAPE, 0);
        dock.wait([&] { return !IsWindowVisible(launcher); }, "launcher stuck after answer");
        std::puts("Dock launcher: F6, Rust batch alias, display-only arithmetic and conversion passed");
        require(hoverPassed, "hover did not open the full group");
        require(keyboardOpened, "keyboard preview fell back to title menu");

        // Deliver a shell restart only to our own synthetic Dock. Verify
        // the same menu HWND is retained for V but retired for tray rows.
        const auto restart = RegisterWindowMessageW(L"TaskbarCreated");
        require(restart != 0, "missing taskbar notification");
        const auto installs = [&] { return UINT_PTR(GetPropW(panel, L"TestTrayVersion")); };
        require(installs() != 0, "synthetic tray was not registered");
        // Pump both UI threads while the Dock renegotiates its tray icon.
        // Do not hold a cross-process SendMessage across a focus transfer.
        const auto replayRestart = [&] {
            const auto before = installs();
            post(panel, restart, 0, 0);
            dock.wait([&] { return installs() > before; }, "missing tray restart acknowledgement");
        };
        key(VK_END);
        key(VK_APPS);
        dock.wait([&] { return IsWindowVisible(menu) && menuCaptured(); }, "V menu unavailable");
        replayRestart();
        require(IsWindowVisible(menu) && menuCaptured(), "restart dismissed an unrelated menu");
        // Nine fixed rows follow 整理托盘. Enter only that local page.
        // Never choose its first item, which would request Explorer data.
        RECT full{};
        require(GetClientRect(menu, &full), "V menu bounds");
        post(menu, WM_KEYDOWN, VK_END, 0);
        for (int i = 0; i < 9; ++i) post(menu, WM_KEYDOWN, VK_UP, 0);
        post(menu, WM_KEYDOWN, VK_RETURN, 0);
        dock.wait([&] {
            RECT compact{};
            return IsWindowVisible(menu) && menuCaptured() && GetClientRect(menu, &compact) &&
                   compact.bottom > 0 && compact.bottom < full.bottom;
        }, "tray organizer did not open");
        replayRestart();
        require(!IsWindowVisible(menu) && !menuCaptured(), "restart left tray rows active");
        std::puts("Dock R5: targeted TaskbarCreated preserved V and dismissed the tray organizer");
    }
    require(reinterpret_cast<UINT_PTR>(GetPropW(panel, L"TestConsentRequests")) == (keepFocus ? 3u : 0u),
            "unexpected capture request");
    post(panel, WM_CLOSE, 0, 0);
    DWORD code{};
    require(WaitForSingleObject(dock.info.hProcess, 5000) == WAIT_OBJECT_0 &&
            GetExitCodeProcess(dock.info.hProcess, &code) && !code, "unclean Dock exit");
    if (keepFocus) {
        const auto slot = std::find(windows.begin(), windows.end(), keepFocus);
        require(slot != windows.end() && !handoff.window && GetForegroundWindow() == keepFocus &&
                dock_fixture::setModel(keepFocus, {}), "lost foreground before fixture handoff");
        handoff.window = keepFocus;
        *slot = nullptr;
    }
    std::ifstream after(file, std::ios::binary);
    using Reader = std::istreambuf_iterator<char>;
    require(std::string(Reader(after), Reader{}) == profile, "cycle mutated the profile");
    after.close();
    if (!cleanup.launcher.empty()) {
        require(fs::remove(cleanup.launcher), "launcher fixture still in use");
        cleanup.launcher.clear();
    }
    require(dock_fixture::clearProfile(directory, tag), "unfinished startup, staged edit or open profile handle");
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    if (argc != 2) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
    try {
        FocusHandoff handoff;
        exercise(argv[1], false, handoff);
        std::puts("Dock cycle: live three-window ring, close, chooser and unchanged profile passed");
        exercise(argv[1], true, handoff);
        std::puts("Dock grouping: Rust launcher hints, native window cycling and chooser passed");
    } catch (const fs::filesystem_error&) {
        std::fputs("Dock cycle: could not prepare isolated profile\n", stderr);
        return 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Dock cycle: %s\n", e.what());
        return 1;
    }
}
