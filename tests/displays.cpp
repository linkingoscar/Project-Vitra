#include "displays.h"
#include "profile_directory.h"
#include "vitra_preferences.h"
#include <cstring>
#include <cstdio>
#include <stdexcept>

namespace {
using namespace vitra::dock;
bool attachSecond{true}, attachThird{};
uint64_t firstKey{}, saved{};
std::vector<Screen> topology()
{
    std::vector<Screen> result{{HMONITOR(1), 100, true, L"A"}};
    if (attachSecond) result.push_back({HMONITOR(2), firstKey, false, L"B"});
    if (attachThird) result.push_back({HMONITOR(3), firstKey + 1, false, L"C"});
    return result;
}

int32_t __cdecl preferences(uint32_t kind, const uint8_t* before, uint32_t n, const uint8_t* after, uint32_t m)
{
    if (kind != VG_DISPLAYS || n != (saved ? 8u : 0u) || (n && memcmp(before, &saved, n)) ||
        (m && m != 8)) return 0;
    if (m) memcpy(&saved, after, m);
    else saved = 0;
    return 1;
}

LRESULT CALLBACK proc(HWND window, UINT message, WPARAM w, LPARAM l)
{
    if (message == WM_CLOSE || message == Displays::stopForPresentation) return 0;
    return DefWindowProcW(window, message, w, l);
}

void pump()
{
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    Sleep(12);
}

void require(bool ok, const char* what)
{
    if (!ok) throw std::runtime_error(what);
}

int fixture(HWND input)
{
    int count{};
    auto args = CommandLineToArgvW(GetCommandLineW(), &count);
    HWND owner{};
    for (int i = 1; args && i < count; ++i)
        if (std::wstring_view(args[i]).starts_with(L"--owner="))
            owner = HWND(wcstoull(args[i] + 8, nullptr, 10));
    if (args) LocalFree(args);
    DWORD pid{};
    if (!GetWindowThreadProcessId(owner, &pid)) return 2;
    firstKey = uint64_t(pid) << 32;
    attachThird = true;
    const bool third = displayKey() != firstKey;
    Displays screens(topology);
    if (!screens.start(input)) return 3;
    if (third && screens.requested() <= 0) return 4;
    screens.ready();
    if (!third) SetPropW(owner, L"FixtureChild", input);
    bool confirmed{};
    while (screens.connected()) {
        if (!third && GetPropW(owner, L"CrashChild")) return 5;
        if (!third && GetPropW(owner, L"UserExit") == input) return 0;
        if (!third && GetPropW(owner, L"DetachChild") == input) {
            attachSecond = false;
            screens.refresh(false);
            if (screens.connected()) return 6;
            SetPropW(owner, L"DetectedDetach", input);
            break;
        }
        if (!third && GetPropW(owner, L"BusyBeforeRead")) {
            SetPropW(owner, L"BlockedBeforeRead", input);
            Sleep(20);
            continue;
        }
        const auto round = screens.requested();
        if (round > 0) {
            // Deliberately ignore wake-ups and hold the acknowledgement, as
            // when the UI cannot finish disposing of a previous frame.
            if (!third && GetPropW(owner, L"BlockChild")) {
                if (InterlockedCompareExchange(screens.cancellation(), 0, 0) == round)
                    SetPropW(owner, L"StopVisible", input);
                Sleep(20);
                continue;
            }
            screens.acknowledge(round);
            confirmed = true;
        } else if (!third && confirmed) {
            SetPropW(owner, L"ReleasedAfterStop", input);
            confirmed = false;
        }
        pump();
    }
    if (!third) Sleep(400); // Keep the old monitor mutex until real process exit.
    return 0;
}

void exercise(HWND input)
{
    const auto root = std::filesystem::current_path() / (L"displays-" + std::to_wstring(GetCurrentProcessId()));
    require(std::filesystem::create_directory(root) && SetEnvironmentVariableW(L"LOCALAPPDATA", root.c_str()),
            "isolate profile");
    firstKey = uint64_t(GetCurrentProcessId()) << 32;
    vg_register_preferences(preferences);
    Displays displays(topology);
    require(displays.start(input) && displays.configure(), "enable group");
    const auto wait = [&](auto done, const char* what) {
        const auto until = GetTickCount64() + 7000;
        for (;;) {
            pump();
            const auto report = displays.poll(true);
            if (done(report)) return;
            require(GetTickCount64() < until, what);
        }
    };
    wait([&](auto& s) { return s.ready == 1 && GetPropW(input, L"FixtureChild"); }, "ready receipt");
    const auto child = GetPropW(input, L"FixtureChild");
    // Both F4 presses finish before the satellite can inspect its channel.
    // Its old session must still be stopped before the release takes effect.
    SetPropW(input, L"BusyBeforeRead", input);
    wait([&](auto&) { return GetPropW(input, L"BlockedBeforeRead") == child; }, "fixture not blocked");
    SetPropW(input, L"BlockChild", input);
    displays.present(true);
    displays.present(false);
    const auto releasing = displays.poll(true);
    require(!releasing.total && releasing.pending == L"B" && !releasing.text().empty(),
            "quick F4 erased the outstanding stop");
    RemovePropW(input, L"BusyBeforeRead");
    wait([&](auto& s) { return s.pending == L"B" && GetPropW(input, L"StopVisible") == child; },
         "stop did not reach the stalled worker after release");
    RemovePropW(input, L"BlockChild");
    wait([&](auto& s) { return s.pending.empty() && GetPropW(input, L"ReleasedAfterStop") == child; },
         "release did not follow the exact stop receipt");
    RemovePropW(input, L"StopVisible");
    SetPropW(input, L"BlockChild", input);
    displays.present(true);
    require(displays.poll(false).stopped == 0, "preemptive local acknowledgement");
    wait([&](auto& s) { return s.timeout && s.total == 2 && s.stopped == 1 && s.pending == L"B" &&
                                GetPropW(input, L"StopVisible") == child; }, "stalled child not identified");
    RemovePropW(input, L"BlockChild");
    wait([](auto& s) { return s.stopped == 2 && !s.timeout; }, "late confirmation");
    displays.present(false);
    SetPropW(input, L"BlockChild", input);
    displays.present(true);
    require(displays.poll(true).stopped == 1, "stale confirmation reused");
    attachThird = true;
    displays.refresh(true);
    wait([](auto& s) { return s.total == 3 && s.stopped == 2 && s.pending == L"B"; }, "new child missed presentation");
    RemovePropW(input, L"BlockChild");
    wait([](auto& s) { return s.stopped == 3; }, "presentation not confirmed on all screens");
    // Disable and immediately re-enable while the old B still holds its mutex.
    require(displays.configure() && displays.configure(), "quick toggle");
    wait([&](auto& s) { return s.ready == 2 && s.stopped == 3 && GetPropW(input, L"FixtureChild") != child; },
         "did not replace delayed old instance after exit");
    SetPropW(input, L"CrashChild", input);
    wait([](auto& s) { return s.ready == 1 && s.stopped == 2; }, "lost child not noticed");
    RemovePropW(input, L"CrashChild");
    wait([](auto& s) { return s.stopped == 3; }, "restart did not inherit presentation");
    // The parent has already seen B reattach by the time B finishes its
    // clean shutdown. No further display-change notification will arrive.
    const auto detached = GetPropW(input, L"FixtureChild");
    SetPropW(input, L"DetachChild", detached);
    wait([&](auto&) { return GetPropW(input, L"DetectedDetach") == detached; }, "child missed detach");
    RemovePropW(input, L"DetachChild");
    displays.refresh(true);
    wait([&](auto& s) { return s.stopped == 3 && GetPropW(input, L"FixtureChild") != detached; },
         "clean exit on disconnect mistaken for a user exit");
    SetPropW(input, L"UserExit", GetPropW(input, L"FixtureChild"));
    wait([](auto& s) { return s.total == 2 && s.ready == 1 && s.stopped == 2; }, "user exit was retried");
    RemovePropW(input, L"UserExit");
    displays.refresh(true);
    require(displays.poll(true).total == 2, "unrelated rescan reopened a dismissed Dock");
    attachSecond = false;
    displays.refresh(false);
    attachSecond = true;
    displays.refresh(true);
    wait([](auto& s) { return s.stopped == 3; }, "replug did not restore a dismissed Dock");
    std::puts("Dock processes: rapid F4 stop latch, local detach and explicit exit passed");
    require(displays.configure(), "disable group");
    wait([](auto& s) { return s.total == 1; }, "children not reaped");
    displays.present(false);
    require(!displays.poll(true).total, "presentation release");
    std::filesystem::remove(root / L"Vitra");
    std::filesystem::remove(root);
    std::puts("Dock processes: startup, timeout names, generation, hotplug, delayed exit, rapid toggle and crash recovery passed");
}
}

int main()
{
    using namespace vitra::dock;
    const auto a = reinterpret_cast<HMONITOR>(UINT_PTR(1));
    const auto b = reinterpret_cast<HMONITOR>(UINT_PTR(2));
    const auto replug = reinterpret_cast<HMONITOR>(UINT_PTR(3));
    const std::vector<Screen> changed{{b, 200, true}, {a, 100, false}};
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = proc;
    wc.lpszClassName = L"VitraDockPanel";
    if (!RegisterClassW(&wc)) return 1;
    auto input = CreateWindowExW(0, wc.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1,
                                 nullptr, nullptr, wc.hInstance, nullptr);
    if (!input) return 1;
    if (displayKey()) return fixture(input);
    if (resolveScreen(changed, 0, 0) != b ||
        resolveScreen(changed, 100, 0) != a || resolveScreen(changed, 100, 200) != b ||
        resolveScreen({{b, 200, true}}, 100, 0) != b || resolveScreen({{b, 200, true}}, 0, 100) ||
        resolveScreen({{replug, 100, false}, {b, 200, true}}, 100, 0) != replug ||
        resolveScreen({}, 100, 0) || resolveScreen({}, 0, 200)) return 1;
    std::puts("Dock display profiles: primary change, unplug, no satellite retargeting and reconnect passed");
    try { exercise(input); }
    catch (const std::exception& e) { std::fprintf(stderr, "Dock process test: %s\n", e.what()); return 1; }
    return 0;
}
