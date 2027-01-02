#include "displays.h"
#include "display_profile.h"
#include "profile_directory.h"
#include "reliability/display_paths.h"
#include "e13/r/display_replay.h"
#include "vitra_preferences.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <cstdio>
#include <stdexcept>
#include <thread>

namespace {
using namespace vitra::dock;
bool attachSecond{true}, attachThird{};
bool swapPrimary{}, duplicate{}, clone{}, firstOnline{true};
uint64_t firstKey{}, saved{};
DisplayPath path(UINT target, uint64_t key)
{
    return {{9, -2}, target, key, 0x12345678}; // intentionally identical models
}
std::vector<Screen> topology()
{
    std::vector<Screen> result;
    if (firstOnline) result.push_back({HMONITOR(1), 100, !swapPrimary, L"A",
        {0,0,3840,2160}, {0,0,3840,2080}, 192, {path(1, 100)}});
    if (attachSecond) {
        result.push_back({HMONITOR(2), firstKey, swapPrimary, L"B",
            {-1920,0,0,1080}, {-1920,0,0,1040}, 120, {path(2, firstKey)}});
        if (clone) result.back().paths.push_back(path(4, firstKey + 2));
        if (duplicate) result.push_back({HMONITOR(4), firstKey, false, L"D"});
    }
    if (attachThird) result.push_back({HMONITOR(3), firstKey + 1, false, L"C", {}, {}, 96,
                                      {path(3, firstKey + 1)}});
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

void identities()
{
    DISPLAYCONFIG_PATH_INFO route{};
    std::array<DISPLAYCONFIG_MODE_INFO, 1> modes{};
    auto& mode = modes.front();
    mode.infoType = DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE;
    mode.sourceMode.position = {-1920, 0};
    require(sourcePosition(route, modes) && sourcePosition(route, modes)->x == -1920, "negative source");
    route.sourceInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
    require(!sourcePosition(route, modes), "missing source index");
    route.sourceInfo.modeInfoIdx = 0;
    mode.adapterId.HighPart = 1;
    require(!sourcePosition(route, modes), "different source adapter");
    mode.adapterId.HighPart = 0;
    mode.infoType = DISPLAYCONFIG_MODE_INFO_TYPE_TARGET;
    require(!sourcePosition(route, modes), "target misread as source");

    const auto history = topology();
    auto now = history;
    const auto scan = identifyDisplays(19, now, history);
    require(scan.revision == 19 && scan.matches[1].screen.dpi == 120 &&
            scan.matches[1].screen.work.left == -1920 && scan.resolve(100, firstKey) == HMONITOR(2),
            "unique paths on identical models");
    now[1].paths[0].target = 1;
    require(!identifyDisplays(20, now).resolve(100, firstKey), "duplicate target");
    now[1].paths[0].adapter.HighPart = 2;
    require(identifyDisplays(21, now).resolve(100, firstKey) == HMONITOR(2), "LUID high part ignored");
    now[1].key = now[1].paths[0].interfaceKey = firstKey + 10;
    const auto drift = identifyDisplays(22, now, history);
    require(drift.matches[1].identity == ScreenIdentity::Rebind && !drift.resolve(100, now[1].key) &&
            drift.matches[1].candidates == std::vector<uint64_t>{100, firstKey},
            "same-model replug selected a historical profile");
    now[1].key = firstKey;
    require(!identifyDisplays(23, now, history).resolve(100, firstKey), "conflicting interface accepted");
    now = history;
    now[1].paths[0].model++;
    require(!identifyDisplays(24, now, history).resolve(100, firstKey), "reused port with new model");
    now[1].incomplete = true;
    require(!identifyDisplays(25, now).resolve(100, firstKey), "incomplete scan");
    now = history;
    now[1].primary = true;
    require(!resolveScreen(now, 0, 0), "multiple primaries");
    now[1].key = 100;
    require(!resolveScreen(now, 100, 0) && !resolveScreen(now, 0, 100), "duplicate key selected");
    std::puts("Dock identities: LUID, source bounds, identical models, profile isolation and interface drift passed");
}

std::vector<Screen> live;
std::vector<uint8_t> mapBytes;
bool mapBusy{};
int32_t __cdecl writeMap(uint32_t kind, const uint8_t* before, uint32_t n, const uint8_t* after, uint32_t m)
{
    if (kind != VG_DISPLAY_LINKS || mapBusy || n != mapBytes.size() ||
        (n && memcmp(before, mapBytes.data(), n)) || !profiles::Map::decode({after, m})) return 0;
    if (!localDirectory(profileRoot())) return 0;
    std::ofstream file(profileRoot() / L"display-links.v1", std::ios::binary);
    if (!file.write(reinterpret_cast<const char*>(after), m)) return 0;
    mapBytes.assign(after, after + m);
    return 1;
}

void scopeChecks(HWND owner)
{
    wchar_t exe[] = L"test", missing[] = L"--display=", shortKey[] = L"--display=1",
            keyArg[] = L"--display=0000000000000064", parent[] = L"--owner=1",
            generation[] = L"--group=2", channel[] = L"--channel=3";
    LPWSTR args[]{exe, keyArg, parent, generation, channel, keyArg};
    require(!parseDisplaySelector(2, args).valid && !parseDisplaySelector(6, args).valid &&
            parseDisplaySelector(5, args).valid && parseDisplaySelector(5, args).key == 100,
            "incomplete selector borrowed the main profile");
    args[1] = missing;
    require(!parseDisplaySelector(5, args).valid, "empty display selector");
    args[1] = shortKey;
    require(!parseDisplaySelector(5, args).valid, "short display selector");
    namespace fs = std::filesystem;
    const auto root = fs::current_path() / (L"preflight-" + std::to_wstring(GetCurrentProcessId()));
    require(fs::create_directory(root) && SetEnvironmentVariableW(L"LOCALAPPDATA", root.c_str()),
            "isolate scope fixture");
    vg_register_preferences(writeMap);
    const auto a = reinterpret_cast<HMONITOR>(UINT_PTR{1});
    const auto b = reinterpret_cast<HMONITOR>(UINT_PTR{2});
    live = {{a, 100, true, L"One", {}, {}, 144, {path(1, 100)}},
            {b, 200, false, L"Two", {}, {}, 96, {path(2, 200)}}};
    auto conflict = live;
    conflict[1].key = 100;
    uint64_t key = 7;
    require(profiles::prepare(conflict) == 0 && vg_profile_scope(&key) < 0 &&
            profileDirectory().empty() && fs::is_empty(root), "ambiguous startup touched disk");
    require(profiles::prepare(live) == 1 && vg_profile_scope(&key) == 1 && key == 0 &&
            fs::is_empty(root), "preflight created a directory");
    const auto enumerate = +[] { return live; };
    {
        Displays panel(enumerate);
        require(panel.start(owner) && !panel.isolated() && panel.configure(), "scope setup");
        const auto original = mapBytes;
        const auto first = panel.identityEpoch();
        panel.refresh(false);
        require(first == panel.identityEpoch(), "stable scan revoked a reveal grant");
        live[0].paths[0].target += 2; // distinct route, same monitor and profile
        panel.refresh(false);
        require(panel.screen() == a && panel.identityEpoch() != first && !panel.isolated(),
                "same handle route change unnoticed");
        live[0].paths[0].model++;
        panel.refresh(false);
        require(panel.screen() == a && panel.isolated() && !panel.configure() &&
                vg_profile_scope(&key) < 0 && profileDirectory().empty(), "reused port wrote old profile");
        const auto request = panel.rebinding();
        require(request && request->from == 100 && request->to == 100, "missing rebind prompt");
        panel.refresh(false);
        require(!panel.commitBinding(*request) && mapBytes == original, "stale confirmation committed");
        panel.present(true);
        require(!panel.rebinding(), "rebound during presentation");
        panel.present(false);
        const auto confirmed = panel.rebinding();
        mapBusy = true;
        require(confirmed && !panel.commitBinding(*confirmed) && mapBytes == original, "lost old map on failure");
        mapBusy = false;
        require(panel.commitBinding(*confirmed) && mapBytes != original && panel.isolated() &&
                vg_profile_scope(&key) < 0, "rebind transferred live authorization");
    }
    require(profiles::prepare(live) == 1, "confirmed history not restored");
    require(!GetPropW(owner, L"Vitra.DisplayGroup"), "retired coordinator left its group on the owner");
    {
        Displays panel(enumerate);
        require(panel.start(owner) && panel.enabled() && !panel.isolated(), "reopened scope");
        const auto removed = live.front();
        live.erase(live.begin());
        live[0].primary = true;
        panel.refresh(false);
        require(panel.screen() == b && panel.isolated() && vg_profile_scope(&key) < 0,
                "temporary fallback adopted main layout");
        live[0].primary = false;
        live.insert(live.begin(), removed);
        panel.refresh(false);
        require(!panel.isolated() && vg_profile_scope(&key) == 1, "returning home was not recognized");
        auto changed = profiles::Map::decode(mapBytes);
        require(changed.has_value(), "map decode");
        ++changed->version;
        auto updated = changed->encode();
        require(writeMap(VG_DISPLAY_LINKS, mapBytes.data(), uint32_t(mapBytes.size()), updated.data(),
                         uint32_t(updated.size())) && vg_profile_scope(&key) < 0, "old process scope survived");
        panel.refresh(false);
        require(panel.isolated() && !panel.rebinding(), "concurrent map ignored");
    }
    require(!profiles::Map::decode(std::span(mapBytes).subspan(1)), "damaged map accepted");
    profiles::Map alias{1, 100, {{100, 0, 100}, {300, 0, 200}}};
    auto first = Screen{a, 100, true, L"One", {}, {}, 96, {path(1, 100)}};
    auto next = Screen{b, 300, false, L"Two", {}, {}, 96, {path(2, 300)}};
    auto selected = alias.classify(1, {first, next});
    require(alias.select(selected, 300) == 200 && !alias.select(selected, 100), "wrong satellite store");
    next.key = next.paths.front().interfaceKey = 200;
    selected = alias.classify(2, {first, next});
    require(!alias.select(selected, 200), "old interface reclaimed a relocated directory");
    require(fs::remove(profileRoot() / L"display-links.v1") && fs::remove(profileRoot()) &&
            fs::remove(root), "scope fixture residue");
    std::puts("Dock preflight: no early writes, same-HMONITOR loss, quarantine, CAS, F4 and rebind passed");
}

// Fail only the optional F4 wake, before any window message can be queued.
BOOL WINAPI dropWake(HWND owner, UINT message, WPARAM, LPARAM)
{
    if (message == Displays::stopForPresentation)
        SetPropW(owner, L"I9Dropped", GetPropW(owner, L"I9Trigger"));
    return FALSE;
}

int stopPeer(HWND input, HWND owner, Displays& screens, bool sibling)
{
    const auto visual = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"",
        WS_POPUP, 0, 0, 1, 1, input, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!visual || !SetPropW(input, L"I9Visual", visual) ||
        !SetPropW(owner, sibling ? L"I9Sibling" : L"I9Initiator", input)) return 20;
    ShowWindow(visual, SW_SHOWNOACTIVATE);
    // No capture source. As in DesktopSession, the worker can observe a stop
    // independently, but it cannot make a blocked UI look responsive.
    const auto observe = [&](std::stop_token token) {
        while (!token.stop_requested()) {
            screens.heartbeat();
            if (screens.stopPending()) {
                const auto marker = GetPropW(owner, L"I9Trigger");
                if (marker) SetPropW(input, L"I9Worker", marker);
                return;
            }
            Sleep(2);
        }
    };
    std::jthread worker(observe);
    screens.ready();
    HANDLE previous{}, grant{}, renewed{}, acknowledged{};
    while (screens.connected()) {
        const auto next = GetPropW(owner, L"I9Grant");
        if (next && grant != next && !screens.stopPending()) {
            if (worker.joinable()) return 28;
            worker = std::jthread(observe);
            grant = next;
            ShowWindow(visual, SW_SHOWNOACTIVATE);
            SetPropW(input, L"I9Granted", grant);
        }
        if (sibling && GetPropW(owner, L"I9Block")) {
            SetPropW(input, L"I9Frozen", input);
            Sleep(5);
            continue;
        }
        const auto marker = GetPropW(owner, L"I9Trigger");
        if (marker && marker != previous) {
            if (!GetPropW(owner, L"I9OnlyPrimary") && (!sibling || GetPropW(owner, L"I9Both"))) {
                if (!screens.requestPresentation()) return 29;
                const auto round = screens.requested();
                screens.present(true);
                screens.present(false);
                if (round <= 0 || screens.requested() != round) return 21;
                SetPropW(input, L"I9Pressed", marker);
            }
            previous = marker;
        }
        if (const auto retry = GetPropW(owner, L"I9Renew"); !sibling && retry && retry != renewed) {
            if (!screens.requestPresentation() || screens.requested() <= 0) return 30;
            renewed = retry;
            SetPropW(input, L"I9Renewed", renewed);
        }
        screens.desktopEdge(1);
        if (const auto round = screens.requested(); round > 0) {
            if (marker && GetPropW(owner, L"I9Trigger") == marker && GetPropW(input, L"I9Worker") == marker) {
                ShowWindow(visual, SW_HIDE);
                if (IsWindowVisible(visual)) return 22;
                if (worker.joinable()) worker.join();
                acknowledged = HANDLE(UINT_PTR(round));
                if (!SetPropW(input, L"I9AckRound", acknowledged)) return 31;
                screens.acknowledge(round);
            }
        } else if (acknowledged && !IsWindowVisible(visual)) {
            SetPropW(input, L"I9Released", acknowledged);
            acknowledged = nullptr;
        }
        pump();
    }
    return DestroyWindow(visual) ? 0 : 23;
}

// The actual UI thread blocks for the entire lifetime of its mock worker.
// There is no UI tick, window message or connected() call to notice the loss.
int orphanPeer(HWND input, HWND observer, Displays& screens)
{
    screens.ready();
    bool stopped{};
    std::thread worker([&] {
        if (screens.stopPending() || !SetPropW(observer, L"I9Orphan", input)) return;
        const auto limit = GetTickCount64() + 10000;
        while (!screens.stopPending() && GetTickCount64() < limit) Sleep(2);
        // The channel is intentionally still open with no F4 or close
        // request. Only the coordinator process handle can be signaled.
        stopped = screens.stopPending() && screens.requested() == 0;
        if (stopped) SetPropW(observer, L"I9OwnerLost", input);
    });
    worker.join();
    return stopped ? 0 : 24;
}

int fixture(HWND input)
{
    int count{};
    auto args = CommandLineToArgvW(GetCommandLineW(), &count);
    HWND owner{};
    bool solid{};
    for (int i = 1; args && i < count; ++i) {
        if (std::wstring_view(args[i]).starts_with(L"--owner="))
            owner = HWND(wcstoull(args[i] + 8, nullptr, 10));
        if (std::wstring_view(args[i]) == L"--solid") solid = true;
    }
    if (args) LocalFree(args);
    if (!solid) return 32;
    DWORD pid{};
    if (!GetWindowThreadProcessId(owner, &pid)) return 2;
    firstKey = uint64_t(pid) << 32;
    attachThird = true;
    const bool third = displayKey() != firstKey;
    const bool controlled = GetPropW(owner, L"I9Peers") != nullptr;
    Displays screens(topology, GetTickCount64, controlled ? dropWake : PostMessageW);
    if (!screens.start(input)) return 3;
    if (controlled) return stopPeer(input, owner, screens, third);
    if (const auto observer = HWND(GetPropW(owner, L"I9Observer"))) return orphanPeer(input, observer, screens);
    if (GetPropW(owner, L"R4Replay")) return display_replay::satellite(input, owner, screens, third, pump);
    if (third && screens.requested() <= 0) return 4;
    screens.ready();
    if (!third) SetPropW(owner, L"FixtureChild", input);
    bool confirmed{};
    LONG lastReceipt{};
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
        screens.heartbeat();
        const auto round = screens.requested();
        if (round > 0) {
            // Deliberately ignore wake-ups and hold the acknowledgement, as
            // when the UI cannot finish disposing of a previous frame.
            if (!third && GetPropW(owner, L"BlockChild")) {
                if (lastReceipt && lastReceipt != round && GetPropW(owner, L"SendStale")) {
                    screens.acknowledge(lastReceipt);
                    SetPropW(owner, L"SentStale", input);
                }
                if (screens.stopPending())
                    SetPropW(owner, L"StopVisible", input);
                Sleep(20);
                continue;
            }
            screens.acknowledge(round);
            lastReceipt = round;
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

struct Process {
    DWORD pid{};
    HANDLE handle{};
    explicit Process(HWND window)
    {
        require(GetWindowThreadProcessId(window, &pid) && pid != GetCurrentProcessId(), "missing fixture process");
        handle = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_INFORMATION, FALSE, pid);
        require(handle != nullptr, "process witness");
    }
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;
    ~Process() { if (handle) CloseHandle(handle); }
    void exited(HWND window) const
    {
        DWORD code{}, current{};
        require(WaitForSingleObject(handle, 1000) == WAIT_OBJECT_0 && GetExitCodeProcess(handle, &code) &&
                code == 0 && (!GetWindowThreadProcessId(window, &current) || current != pid),
                "satellite failed or retained its panel");
    }
};

struct Resources {
    DWORD handles{}, user{}, gdi{};
    static Resources sample(HANDLE process)
    {
        Resources result;
        require(GetProcessHandleCount(process, &result.handles), "no handle counter");
        result.user = GetGuiResources(process, GR_USEROBJECTS);
        SetLastError(ERROR_SUCCESS);
        result.gdi = GetGuiResources(process, GR_GDIOBJECTS);
        require(result.user && (result.gdi || GetLastError() == ERROR_SUCCESS), "no GUI counters");
        return result;
    }
    void compare(const Resources& warm, const char* role) const
    {
        std::printf("R4 %s stopped cycle2=%lu/%lu/%lu cycle6=%lu/%lu/%lu (handles/user/gdi)\n",
                    role, warm.handles, warm.user, warm.gdi, handles, user, gdi);
        require(user <= warm.user && gdi <= warm.gdi && handles <= warm.handles + 1,
                "retired resource growth");
    }
};

template<class Predicate>
Displays::Report waitReport(Displays& displays, bool localStopped, Predicate condition, const char* reason)
{
    const auto deadline = GetTickCount64() + 5000;
    do {
        pump();
        auto report = displays.poll(localStopped);
        if (condition(report)) return report;
    } while (GetTickCount64() < deadline);
    throw std::runtime_error(reason);
}

ULONGLONG receiverTime{};
ULONGLONG WINAPI receiverClock() { return receiverTime; }

void independentStop(HWND input)
{
    attachThird = true;
    receiverTime = 5000;
    Displays screens(topology, receiverClock, dropWake);
    require(SetPropW(input, L"I9Peers", input) && screens.start(input) && screens.configure(),
            "I9 peer group");
    waitReport(screens, false, [&](const auto& s) {
        return s.ready == 2 && screens.desktopEdgeFor(firstKey) == 1u &&
               screens.desktopEdgeFor(firstKey + 1) == 1u;
    }, "missing interactive entries");
    const auto first = HWND(GetPropW(input, L"I9Initiator"));
    const auto sibling = HWND(GetPropW(input, L"I9Sibling"));
    const auto visual = HWND(GetPropW(sibling, L"I9Visual"));
    Process initiator(first), other(sibling);
    require(SetPropW(input, L"I9Block", input), "freeze sibling UI");
    waitReport(screens, false, [&](const auto&) { return GetPropW(sibling, L"I9Frozen"); }, "UI not frozen");
    // Poll once more to consume any final UI beat before advancing time.
    screens.poll(false);
    receiverTime += 1999;
    require(screens.desktopEdgeFor(firstKey + 1) == 1u, "premature UI expiry");
    ++receiverTime;
    require(!screens.desktopEdgeFor(firstKey + 1), "UI still ready at two seconds");
    ++receiverTime;
    waitReport(screens, false, [&](const auto& s) {
        return s.ready == 1 && s.unavailable == L"C" && !screens.desktopEdgeFor(firstKey + 1);
    }, "background worker renewed expired entry");
    ULONGLONG worst{};
    for (UINT_PTR cycle = 1; cycle <= 10; ++cycle) {
        const auto marker = HANDLE(cycle);
        if (cycle > 1) {
            if (cycle == 2) require(SetPropW(input, L"I9OnlyPrimary", input), "primary only");
            else {
                RemovePropW(input, L"I9OnlyPrimary");
                require(SetPropW(input, L"I9Both", input), "arm concurrent F4");
            }
            require(SetPropW(input, L"I9Grant", marker), "fresh grant");
            waitReport(screens, false, [&](const auto&) {
                return GetPropW(first, L"I9Granted") == marker && GetPropW(sibling, L"I9Granted") == marker;
            }, "synthetic grant did not arrive");
        }
        require(IsWindowVisible(visual) && !screens.stopPending(), "stop already pending");
        std::atomic_bool stopped{};
        std::jthread worker([&](std::stop_token token) {
            while (!token.stop_requested() && !screens.stopPending()) Sleep(1);
            stopped = screens.stopPending();
        });
        const auto began = GetTickCount64();
        require(SetPropW(input, L"I9Trigger", marker), "arm satellite F4");
        if (cycle >= 2) require(screens.requestPresentation(), "primary F4 was not latched");
        // No coordinator pump, syncPresentation or poll. Even the wake
        // originating at the satellite fails. All three workers must stop.
        while (!(stopped && GetPropW(input, L"I9Dropped") == marker &&
                 GetPropW(first, L"I9Worker") == marker && GetPropW(sibling, L"I9Worker") == marker &&
                 (cycle == 2 || GetPropW(first, L"I9Pressed") == marker) &&
                 (cycle <= 2 || GetPropW(sibling, L"I9Pressed") == marker))) {
            require(GetTickCount64() - began < 2000, "F4 depended on the owner UI or a window message");
            Sleep(2);
        }
        worker.join();
        require(screens.presentationRequested(), "no stop to adopt after a lost wake");
        screens.present(true);
        require(screens.requestPresentation(), "duplicate F4 rejected");
        if (cycle == 1) {
            require(IsWindowVisible(visual), "satellite exit or lost stop");
            const auto incomplete = screens.poll(false);
            require(incomplete.total == 3 && incomplete.stopped <= 1 &&
                    incomplete.pending.find(L"C") != std::wstring::npos, "confirmed before visual teardown");
            RemovePropW(input, L"I9Block");
        }
        waitReport(screens, true, [&](const auto& s) {
            return s.ready == 2 && s.stopped == 3 && !s.timeout && !IsWindowVisible(visual) &&
                   screens.desktopEdgeFor(firstKey + 1) == 1u;
        }, "group did not revalidate after UI recovery");
        worst = std::max(worst, GetTickCount64() - began);
        require(worst <= 2000, "I9 F4 missed the visual deadline");
        const auto initialRound = GetPropW(first, L"I9AckRound");
        screens.present(false);
        require(screens.poll(false).pending == L"主 Dock" && screens.stopPending(),
                "release ignored unconfirmed local teardown");
        if (cycle >= 3) {
            // Race the last confirmation against an explicit new stop. In
            // the first replay the request is guaranteed to win. In later
            // replays either side may win, but release cannot erase it.
            require(SetPropW(input, L"I9Renew", marker), "arm exit race");
            if (cycle > 3) screens.poll(true);
            const auto deadline = GetTickCount64() + 2000;
            while (GetPropW(first, L"I9Renewed") != marker) {
                require(GetTickCount64() < deadline, "F4 renewal stalled");
                Sleep(2);
            }
            screens.poll(true);
            require(screens.presentationRequested() && screens.stopPending(), "exit swallowed a concurrent F4");
            screens.present(true);
            waitReport(screens, true, [](const auto& s) { return s.stopped == 3; }, "renewed stop not settled");
            require(GetPropW(first, L"I9AckRound") != initialRound, "renewal reused a settled round");
            screens.present(false);
        }
        // A release can be observed just before the renewal wins. Require
        // both peers to have seen the release of the final round itself.
        const auto release = GetPropW(first, L"I9AckRound");
        require(release && GetPropW(sibling, L"I9AckRound") == release, "inconsistent final receipts");
        waitReport(screens, true, [&](const auto& s) {
            return !s.total && !screens.stopPending() && GetPropW(first, L"I9Released") == release &&
                   GetPropW(sibling, L"I9Released") == release;
        }, "failed to release settled round");
        require(!IsWindowVisible(visual) && !screens.presentationRequested(), "release restored an old grant");
    }
    require(screens.configure(), "close independent group");
    initiator.exited(first);
    other.exited(sibling);
    screens.poll(true);
    for (auto name : {L"I9Peers", L"I9Trigger", L"I9Dropped", L"I9Both", L"I9Grant", L"I9Renew",
                      L"I9Initiator", L"I9Sibling"})
        RemovePropW(input, name);
    attachThird = false;
    std::printf("F02-2/4: 10 cycles, 3 workers, lost primary/satellite wakes, exit races, "
                "UI expiry 1999/2000/2001, worst_ms=%llu\n", worst);
}

// A disposable coordinator only. ExitProcess bypasses the Displays destructor,
// so the satellite receives neither the normal terminal signal nor WM_CLOSE.
int lostCoordinator(HWND input, HWND observer)
{
    if (!SetEnvironmentVariableW(L"LOCALAPPDATA", L"") || !SetPropW(input, L"I9Observer", observer)) return 25;
    firstKey = uint64_t(GetCurrentProcessId()) << 32;
    vg_register_preferences(preferences);
    Displays screens(topology);
    if (!screens.start(input) || !screens.configure()) return 26;
    screens.poll(false);
    const auto limit = GetTickCount64() + 10000;
    while (GetTickCount64() < limit) {
        if (GetPropW(observer, L"I9Exit") == input) ExitProcess(88);
        pump();
    }
    return 27;
}

void ownerLoss(HWND input)
{
    wchar_t exe[32768]{};
    const auto n = GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
    require(n && n < ARRAYSIZE(exe), "test executable location");
    auto cmd = L"\"" + std::wstring(exe) + L"\" --i9-orphan " + std::to_wstring(UINT_PTR(input));
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    require(CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process),
            "start disposable coordinator");
    CloseHandle(process.hThread);
    const auto limit = GetTickCount64() + 7000;
    while (!GetPropW(input, L"I9Orphan") && WaitForSingleObject(process.hProcess, 0) == WAIT_TIMEOUT &&
           GetTickCount64() < limit) pump();
    const auto panel = HWND(GetPropW(input, L"I9Orphan"));
    Process orphan(panel);
    HWND parent{};
    while ((parent = FindWindowExW(nullptr, parent, L"VitraDockPanel", nullptr))) {
        DWORD pid{};
        GetWindowThreadProcessId(parent, &pid);
        if (pid == process.dwProcessId) break;
    }
    require(parent && !GetPropW(input, L"I9OwnerLost") && SetPropW(input, L"I9Exit", parent),
            "unexpected early cancellation");
    DWORD code{};
    const bool exited = WaitForSingleObject(process.hProcess, 2000) == WAIT_OBJECT_0 &&
        GetExitCodeProcess(process.hProcess, &code) && code == 88;
    CloseHandle(process.hProcess);
    require(exited, "disposable coordinator remained alive");
    orphan.exited(panel);
    require(RemovePropW(input, L"I9OwnerLost") == panel, "blocked UI kept worker alive after owner exit");
    RemovePropW(input, L"I9Orphan");
    RemovePropW(input, L"I9Exit");
    std::puts("F02-3: lost coordinator, blocked satellite UI, worker stopped independently");
}

void reentry(HWND input, Displays& displays)
{
    using Clock = std::chrono::steady_clock;
    attachThird = false;
    require(SetPropW(input, L"R4Replay", input) && displays.configure(), "enable retirement group");
    const auto until = [&](bool localStopped, auto condition, const char* reason) {
        return waitReport(displays, localStopped, condition, reason);
    };
    until(false, [&](const auto& s) { return s.ready == 1 && GetPropW(input, L"R4Panel"); }, "R4 startup");
    auto panel = HWND(GetPropW(input, L"R4Panel"));
    Process witness(panel);
    Resources ownerWarm{}, childWarm{};
    double worst{};
    for (UINT_PTR cycle = 1; cycle <= 6; ++cycle) {
        const auto grant = HANDLE(cycle);
        require(SetPropW(input, L"R4Hold", input) && SetPropW(input, L"R4Grant", grant), "fixture controls");
        until(false, [&](const auto&) { return GetPropW(panel, L"R4Started") == grant; }, "fresh grant");
        auto visual = HWND(GetPropW(panel, L"R4Surface"));
        require(visual && IsWindowVisible(visual), "synthetic visual missing");
        const auto started = Clock::now();
        displays.present(true);
        until(false, [&](const auto& s) {
            return s.total == 2 && !s.stopped && GetPropW(panel, L"R4Held") && !IsWindowVisible(visual);
        }, "child did not observe stop before join");
        const auto old = GetPropW(panel, L"R4Held");
        displays.present(false);
        require(displays.poll(false).pending == L"主 Dock、B" && displays.stopPending(),
                "unjoined coordinator or worker released");
        displays.present(true);
        displays.present(true); // A duplicate request must not advance the round.
        until(true, [&](const auto& s) {
            return s.total == 2 && s.stopped == 1 && s.pending == L"B" &&
                   GetPropW(panel, L"R4Stale") == old && GetPropW(panel, L"R4Held") != old;
        }, "old receipt covered the reentrant round");
        const auto active = GetPropW(panel, L"R4Held");
        attachThird = true;
        displays.refresh(true);
        const auto deferred = displays.poll(true, false);
        require(deferred.total == 3 && deferred.ready == 1 && deferred.stopped == 1 &&
                !GetPropW(input, L"R4Third"), "suspended scan started a satellite");
        until(true, [&](const auto& s) {
            return s.ready == 2 && s.stopped == 2 && s.pending == L"B" && GetPropW(input, L"R4Third");
        }, "late join did not inherit current F4");
        require(GetPropW(panel, L"R4Held") == active && GetPropW(panel, L"R4Retired") != grant,
                "rescan changed F4 or counted an active worker");
        RemovePropW(input, L"R4Hold");
        const auto receipt = until(true, [&](const auto& s) {
            if (s.stopped != 3) return false;
            require(!s.timeout && s.pending.empty() && GetPropW(panel, L"R4Retired") == grant &&
                    !GetPropW(panel, L"R4Surface") && !IsWindow(visual), "receipt before retirement");
            return true;
        }, "join did not settle");
        const auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
        worst = std::max(worst, elapsed);
        unsigned residual = unsigned(IsWindow(visual) != FALSE);
        {
            auto satellite = HWND(RemovePropW(input, L"R4Third"));
            Process unplugged(satellite);
            attachThird = false;
            displays.refresh(true);
            until(true, [](const auto& s) { return s.total == 2 && s.stopped == 2; }, "unplug not reaped");
            unplugged.exited(satellite);
            residual += unsigned(IsWindow(satellite) != FALSE);
        }
        const auto parent = Resources::sample(GetCurrentProcess());
        const auto child = Resources::sample(witness.handle);
        std::printf("R4 cycle=%llu stopped=%u/%u timeout=%d stop_ms=%.2f "
                    "child_handles_user_gdi=%lu/%lu/%lu owner_handles_user_gdi=%lu/%lu/%lu residual_windows=%u\n",
                    cycle, receipt.stopped, receipt.total, int(receipt.timeout), elapsed,
                    child.handles, child.user, child.gdi, parent.handles, parent.user, parent.gdi, residual);
        require(!residual, "R4 retained retired windows");
        if (cycle == 2) { ownerWarm = parent; childWarm = child; }
        if (cycle == 6) {
            parent.compare(ownerWarm, "coordinator");
            child.compare(childWarm, "satellite");
        }
        displays.present(false);
        until(true, [&](const auto& s) {
            return !s.total && s.pending.empty() && GetPropW(panel, L"R4Released") == grant;
        }, "current receipt did not release");
        pump();
        require(!GetPropW(panel, L"R4Surface") && !GetPropW(panel, L"R4Held"), "old grant replayed");
    }
    require(displays.configure(), "close replay group");
    witness.exited(panel);
    displays.poll(false);
    for (auto name : {L"R4Grant", L"R4Panel", L"R4Replay"}) RemovePropW(input, name);
    std::printf("R4 synthetic cycles=6 stale_rejected=6 joins=6 unplugged=6 retired=6 "
                "surviving_panels=0 worst_stop_to_receipt_ms=%.2f (includes held worker and process start)\n", worst);
}

unsigned panels(HWND owner)
{
    unsigned count{};
    HWND panel{};
    while ((panel = FindWindowExW(nullptr, panel, L"VitraDockPanel", nullptr)))
        if (GetPropW(panel, L"R5Owner") == owner) ++count;
    return count;
}

void reconnect(HWND input, Displays& displays)
{
    using display_replay::Timeline;
    const Timeline control{input};
    const auto until = [&](auto condition, const char* reason) {
        return waitReport(displays, true, condition, reason);
    };
    const auto panel = [&] { return HWND(GetPropW(input, L"R4Panel")); };
    const auto pending = [](const Displays::Report& s) {
        return s.total == 2 && s.stopped == 1 && s.pending == L"B";
    };
    require(SetPropW(input, L"R4Replay", input), "R5 controls");
    attachThird = false;
    for (unsigned cycle = 1; cycle <= 10; ++cycle) {
        const bool unplugDuringJoin = cycle != 1;
        const bool forceTimeout = cycle == 2;
        const auto baseline = Resources::sample(GetCurrentProcess());
        const auto grant = HANDLE(UINT_PTR(1000 + cycle));
        require(displays.configure() && SetPropW(input, L"R4Hold", input) &&
                SetPropW(input, L"R4Grant", grant), "R5 start");
        until([&](const auto& s) {
            return s.ready == 1 && panel() && GetPropW(panel(), L"R4Started") == grant;
        }, "R5 active panel");
        const auto first = panel();
        const auto visual = HWND(GetPropW(first, L"R4Surface"));
        require(visual && IsWindowVisible(visual) && panels(input) == 1, "R5 missing visual");
        Resources running{}, retired{};
        LONG old{}, current{};
        unsigned initial{}, stale{};
        ULONGLONG timedOutAt{}, confirmedAt{}, hiddenAt{};
        Displays::Report confirmed;
        {
            Process prior(first);
            running = Resources::sample(prior.handle);
            const auto started = GetTickCount64();
            displays.present(true);
            until([&](const auto& s) {
                old = LONG(UINT_PTR(GetPropW(first, L"R4Held")));
                return old > 0 && pending(s) && !IsWindowVisible(visual);
            }, "R5 stop latch");
            hiddenAt = GetTickCount64() - started;
            require(hiddenAt <= 2000, "R5 old synthetic visual survived the F4 deadline");
            if (!unplugDuringJoin) {
                RemovePropW(input, L"R4Hold");
                until([](const auto& s) { return s.stopped == 2; }, "R5 initial stop");
            }
            initial = displays.poll(true).stopped;
            require(initial == (unplugDuringJoin ? 1u : 2u) && control.holdExit(first) && control.holdReceipt(),
                    "R5 initial acknowledgement");
            attachSecond = false;
            displays.refresh(true);
            until([&](const auto& s) {
                return !s.ready && pending(s) && Timeline::closing(first);
            }, "R5 offline process kept receipt");
            RemovePropW(input, L"R4Hold");
            retired = Resources::sample(prior.handle);
            // The child publishes Retired only after join, KillTimer,
            // DestroyWindow and DeleteObject all succeed. Process totals
            // include cached GUI resources. Check for growth separately.
            std::printf("R5 retire cycle=%u joined_and_disposed=%d visual_alive=%d "
                        "handles_user_gdi=%lu/%lu/%lu->%lu/%lu/%lu\n", cycle,
                        int(GetPropW(first, L"R4Retired") == grant), int(IsWindow(visual)),
                        running.handles, running.user, running.gdi, retired.handles, retired.user, retired.gdi);
            require(GetPropW(first, L"R4Retired") == grant, "R5 child did not finish disposal");
            require(!IsWindow(visual) && !GetPropW(first, L"R4Surface"), "R5 visual survived retirement");
            require(retired.user <= running.user && retired.gdi <= running.gdi &&
                    retired.handles <= running.handles + 1, "R5 child resources grew after disposal");
            // Re-enter while offline. Replay the previous receipt first on
            // the terminal channel, then from a successor with the same key.
            displays.present(false);
            displays.present(true);
            const auto start = GetTickCount64();
            require(control.inject(old), "R5 old receipt control");
            until([&](const auto& s) {
                require(pending(s) && !s.ready, "R5 terminal receipt counted");
                return Timeline::attempted(first) == old;
            }, "R5 terminal receipt not sent");
            ++stale;
            if (forceTimeout) control.clearInjection();
            attachSecond = true;
            displays.refresh(true);
            const auto rejoined = displays.poll(true);
            require(pending(rejoined) && !rejoined.ready && !rejoined.timeout, "R5 replug reused old state");
            until([&](const auto& s) {
                require(pending(s) && !s.ready && panel() == first, "R5 timeout promoted a closing panel");
                if (s.timeout && !timedOutAt) timedOutAt = GetTickCount64() - start;
                return !forceTimeout || (s.timeout && s.unavailable == L"B");
            }, "R5 missing timeout or unavailable status");
            require(panels(input) == 1 && WaitForSingleObject(prior.handle, 0) == WAIT_TIMEOUT &&
                    RemovePropW(input, L"R4Panel") == first, "R5 duplicate or early exit");
            control.releaseExit();
            prior.exited(first);
            const auto deferred = displays.poll(true, false);
            require(!deferred.ready && pending(deferred) && !panel() && !panels(input),
                    "R5 successor started during suspension");
            until([&](const auto& s) {
                require(pending(s), "R5 predecessor stopped a replacement");
                if (s.timeout && !timedOutAt) timedOutAt = GetTickCount64() - start;
                if (!s.ready || !panel()) return false;
                current = Timeline::waiting(panel());
                return current > 0 && (forceTimeout || Timeline::attempted(panel()) == old);
            }, "R5 replacement did not inherit F4");
            const auto replacement = panel();
            Process next(replacement);
            require(current != old && prior.pid != next.pid && panels(input) == 1 &&
                    !GetPropW(replacement, L"R4Started") && !GetPropW(replacement, L"R4Surface"),
                    "R5 successor reused old request or grant");
            if (!forceTimeout) {
                require(pending(displays.poll(true)), "R5 stale replacement receipt accepted");
                ++stale;
            }
            control.releaseReceipt();
            confirmed = until([](const auto& s) {
                return s.total == 2 && s.stopped == 2 && !s.timeout && s.pending.empty() && s.unavailable.empty();
            }, "R5 current acknowledgement");
            confirmedAt = GetTickCount64() - start;
            if (forceTimeout) {
                // Don't let the child's regular polling loop repair a lost
                // confirmation before the coordinator can observe it.
                require(control.holdReceipt() && control.inject(old), "R5 post-confirmation injection");
                until([&](const auto& s) {
                    require(s.stopped == 2 && !s.timeout, "R5 stale overwrote valid receipt");
                    return Timeline::attempted(replacement) == old;
                }, "R5 post-confirmation attempt");
                require(displays.poll(true).stopped == 2, "R5 lost current receipt");
                ++stale;
            }
            control.clearInjection();
            displays.present(false);
            until([&](const auto& s) {
                return !s.total && s.pending.empty() && GetPropW(replacement, L"R4Released") == grant;
            }, "R5 replacement did not release");
            control.releaseReceipt();
            pump();
            require(!GetPropW(replacement, L"R4Started") && !GetPropW(replacement, L"R4Surface"),
                    "R5 release replayed authorization");
            RemovePropW(input, L"R4Grant");
            require(displays.configure(), "R5 disable");
            next.exited(replacement);
            displays.poll(false);
            RemovePropW(input, L"R4Panel");
        }
        const auto after = Resources::sample(GetCurrentProcess());
        const auto residual = panels(input) + unsigned(IsWindow(visual) != FALSE);
        std::printf("R5 cycle=%u clear_ms=%llu unplug_during_join=%d old=%ld current=%ld initial=%u/2 stopped=%u/%u "
                    "stale_rejected=%u timeout_ms=%llu confirmed_ms=%llu "
                    "owner_handles_user_gdi=%lu/%lu/%lu->%lu/%lu/%lu residual_windows=%u\n",
                    cycle, hiddenAt, int(unplugDuringJoin), old, current, initial, confirmed.stopped, confirmed.total,
                    stale, timedOutAt, confirmedAt, baseline.handles, baseline.user, baseline.gdi,
                    after.handles, after.user, after.gdi, residual);
        require(stale == 2 && bool(timedOutAt) == forceTimeout && !residual &&
                after.handles <= baseline.handles + 1 && after.user <= baseline.user && after.gdi <= baseline.gdi,
                "R5 residue or unexpected recovery");
    }
    RemovePropW(input, L"R4Replay");
}

// Unlike the F4 retirement replay, the first revocation here is the
// removal of an actively rendering screen. No group stop is requested.
void disconnectLive(HWND input, Displays& displays)
{
    using display_replay::Timeline;
    const Timeline control{input};
    const auto panel = [&] { return HWND(GetPropW(input, L"R4Panel")); };
    const auto until = [&](auto condition, const char* reason) {
        return waitReport(displays, false, [&](const auto& s) {
            require(!displays.stopPending() && !s.total && !s.stopped && s.pending.empty(),
                    "direct disconnect accidentally used group revocation");
            return condition(s);
        }, reason);
    };
    const auto solid = [&](HANDLE probe) {
        until([&](const auto& s) { return s.ready == 1 && panel(); }, "missing solid satellite");
        const auto current = panel();
        require(SetPropW(current, L"R5CheckSolid", probe), "cannot probe replacement");
        until([&](const auto& s) {
            require(panel() == current && !GetPropW(current, L"R4LocalGrant") &&
                    !GetPropW(current, L"R4Started") && !GetPropW(current, L"R4Surface"),
                    "reconnected satellite inherited a grant or started rendering");
            return s.ready == 1 && GetPropW(current, L"R5Solid") == probe;
        }, "replacement did not confirm solid startup");
        return current;
    };
    attachThird = false;
    require(attachSecond && !GetPropW(input, L"R4Hold") && !GetPropW(input, L"R4Grant") &&
            SetPropW(input, L"R4Replay", input) && displays.configure(), "direct disconnect setup");
    auto active = solid(input);
    for (UINT_PTR cycle = 1; cycle <= 10; ++cycle) {
        const auto grant = HANDLE(2000 + cycle);
        Process prior(active);
        require(SetPropW(active, L"R4LocalGrant", grant), "cannot grant current satellite");
        until([&](const auto& s) {
            return s.ready == 1 && GetPropW(active, L"R4Started") == grant;
        }, "direct disconnect requires an active worker");
        const auto visual = HWND(GetPropW(active, L"R4Surface"));
        require(visual && IsWindowVisible(visual) && panels(input) == 1 && control.holdExit(active),
                "missing live visual before direct disconnect");
        const auto began = GetTickCount64();
        attachSecond = false;
        displays.refresh(true);
        until([&](const auto& s) {
            return !s.ready && Timeline::closing(active) && GetPropW(active, L"R4Retired") == grant &&
                   !GetPropW(active, L"R4Surface") && !IsWindow(visual);
        }, "terminal signal did not retire the visible worker");
        const auto elapsed = GetTickCount64() - began;
        require(elapsed <= 2000 && WaitForSingleObject(prior.handle, 0) == WAIT_TIMEOUT,
                "old surface outlived the deadline or needed process exit");
        attachSecond = true;
        displays.refresh(true);
        require(!displays.poll(false).ready && panel() == active && panels(input) == 1,
                "old satellite stayed eligible or overlapped its successor");
        RemovePropW(input, L"R4Panel");
        control.releaseExit();
        prior.exited(active);
        active = solid(grant);
        DWORD pid{};
        require(GetWindowThreadProcessId(active, &pid) && pid != prior.pid && panels(input) == 1,
                "direct reconnect reused the previous process");
        std::printf("R6 live disconnect cycle=%llu clear_ms=%llu joined=1 residual_surfaces=0 "
                    "reconnected_solid=1 group_stops=0\n", cycle, elapsed);
    }
    Process last(active);
    require(displays.configure(), "close direct disconnect group");
    last.exited(active);
    displays.poll(false);
    require(!panels(input), "direct disconnect left a panel");
    RemovePropW(input, L"R4Panel");
    RemovePropW(input, L"R4Replay");
}

void exercise(HWND input)
{
    const auto root = std::filesystem::current_path() / (L"displays-" + std::to_wstring(GetCurrentProcessId()));
    require(std::filesystem::create_directory(root) && SetEnvironmentVariableW(L"LOCALAPPDATA", root.c_str()),
            "isolate profile");
    firstKey = uint64_t(GetCurrentProcessId()) << 32;
    identities();
    vg_register_preferences(preferences);
    Displays displays(topology);
    require(displays.start(input), "start coordinator");
    swapPrimary = duplicate = true;
    require(!displays.configure() && !saved, "ambiguous primary persisted");
    swapPrimary = duplicate = false;
    require(displays.configure() && saved == 100, "enable group");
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
    const auto blockedAt = GetTickCount64();
    displays.present(true);
    require(displays.poll(false).stopped == 0, "preemptive local acknowledgement");
    wait([&](auto& s) { return s.timeout && s.total == 2 && s.stopped == 1 && s.pending == L"B" &&
                                GetPropW(input, L"StopVisible") == child; }, "stalled child not identified");
    std::printf("R4 injected_timeout_ms=%llu pending=1 unconfirmed=1\n", GetTickCount64() - blockedAt);
    RemovePropW(input, L"BlockChild");
    wait([](auto& s) { return s.stopped == 2 && !s.timeout; }, "late confirmation");
    // F4 is already over two seconds old. A late join starts its own timeout.
    attachThird = true;
    displays.refresh(true);
    const auto joined = displays.poll(true, false);
    require(joined.total == 3 && joined.pending == L"C" && !joined.timeout, "new screen inherited old timeout");
    wait([](auto& s) { return s.stopped == 3; }, "new screen failed to stop");
    displays.present(false);
    SetPropW(input, L"BlockChild", input);
    SetPropW(input, L"SendStale", input);
    displays.present(true);
    wait([&](auto& s) { return GetPropW(input, L"SentStale") == child && s.total == 3 &&
                               s.stopped == 2 && s.pending == L"B"; }, "stale receipt accepted");
    RemovePropW(input, L"SendStale");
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
    require(displays.poll(true).stopped == 2, "detached child retained its stop receipt");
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
    swapPrimary = true;
    displays.refresh(true);
    require(displays.screen() == HMONITOR(1) && displays.poll(true).stopped == 3, "primary swap moved home");
    firstOnline = false;
    displays.refresh(true);
    require(displays.screen() == HMONITOR(2), "offline home fallback");
    wait([](auto& s) { return s.total == 2 && s.stopped == 2; }, "two instances on fallback screen");
    firstOnline = true;
    swapPrimary = false;
    displays.refresh(true);
    wait([](auto& s) { return s.stopped == 3; }, "home return");
    for (bool* conflict : {&duplicate, &clone}) {
        *conflict = true;
        displays.refresh(true);
        const auto& scan = displays.topology();
        require(!scan.resolve(100, firstKey) && scan.matches[1].identity ==
                (duplicate ? ScreenIdentity::Collision : ScreenIdentity::Clone), "conflict not isolated");
        wait([](auto& s) { return s.total == 2 && s.stopped == 2; }, "conflicting satellite not retired");
        displays.refresh(true);
        require(displays.poll(true).total == 2 && saved == 100, "rescan relaunched conflict or changed profile");
        *conflict = false;
        displays.refresh(true);
        wait([](auto& s) { return s.stopped == 3; }, "resolved satellite missed F4");
    }
    std::puts("Dock processes: stale receipt injection, late join, primary migration, duplicate and clone isolation passed");
    std::puts("Dock processes: rapid F4 stop latch, local detach and explicit exit passed");
    require(displays.configure(), "disable group");
    wait([](auto& s) { return s.total == 1; }, "children not reaped");
    displays.present(false);
    require(!displays.poll(true).total, "presentation release");
    reentry(input, displays);
    reconnect(input, displays);
    disconnectLive(input, displays);
    independentStop(input);
    ownerLoss(input);
    std::filesystem::remove(root / L"Vitra");
    std::filesystem::remove(root);
    std::puts("Dock processes: startup, timeout names, generation, hotplug, delayed exit, rapid toggle and crash recovery passed");
}
}

int main(int argc, char** argv)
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
    if (argc == 3 && !std::strcmp(argv[1], "--i9-orphan"))
        return lostCoordinator(input, HWND(std::strtoull(argv[2], nullptr, 10)));
    if (resolveScreen(changed, 0, 0) != b ||
        resolveScreen(changed, 100, 0) != a || resolveScreen(changed, 100, 200) != b ||
        resolveScreen({{b, 200, true}}, 100, 0) != b || resolveScreen({{b, 200, true}}, 0, 100) ||
        resolveScreen({{replug, 100, false}, {b, 200, true}}, 100, 0) != replug ||
        resolveScreen({}, 100, 0) || resolveScreen({}, 0, 200)) return 1;
    std::puts("Dock display profiles: primary change, unplug, no satellite retargeting and reconnect passed");
    try { exercise(input); scopeChecks(input); }
    catch (const std::exception& e) { std::fprintf(stderr, "Dock process test: %s\n", e.what()); return 1; }
    return 0;
}
