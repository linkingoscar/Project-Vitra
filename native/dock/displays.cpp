// ConnectedDisplays and ResolveDisplay adapted from Atrium Desktop 8fda9ca,
// native/core/shell/displays.cpp, MIT. Copyright (c) 2026 wynter-yaxley
// and Atrium Desktop contributors.
#include "displays.h"
#include "profile_directory.h"
#include "vitra_preferences.h"
#include <array>
#include <span>
#include <algorithm>
#include <string>

namespace vitra::dock {
namespace {
constexpr auto group = L"Vitra.DisplayGroup";
uint64_t keyFor(std::wstring_view id)
{
    // File-name discriminator only, never used for authorization.
    uint64_t key = 14695981039346656037ull;
    for (const auto c : id) key = (key ^ towupper(c)) * 1099511628211ull;
    return key ? key : 1;
}

std::vector<Screen> connectedDisplays()
{
    std::vector<Screen> displays;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        if (!GetMonitorInfoW(monitor, &info)) return TRUE;
        std::wstring id = info.szDevice;
        DISPLAY_DEVICEW device{sizeof(device)};
        for (DWORD i = 0; EnumDisplayDevicesW(info.szDevice, i, &device, EDD_GET_DEVICE_INTERFACE_NAME); ++i) {
            if (device.DeviceID[0] && (!i || (device.StateFlags & DISPLAY_DEVICE_ACTIVE))) {
                id = device.DeviceID;
                if (device.StateFlags & DISPLAY_DEVICE_ACTIVE) break;
            }
            device = {sizeof(device)};
        }
        auto& list = *reinterpret_cast<std::vector<Screen>*>(data);
        const std::wstring name = info.szDevice;
        const auto pos = name.find(L"DISPLAY");
        list.push_back({monitor, keyFor(id), (info.dwFlags & MONITORINFOF_PRIMARY) != 0,
                        pos == name.npos ? name : L"屏幕 " + name.substr(pos + 7)});
        return TRUE;
    }, reinterpret_cast<LPARAM>(&displays));
    return displays;
}

uint64_t savedHome()
{
    const auto dir = profileDirectory();
    if (dir.empty()) return 0;
    const auto file = CreateFileW((dir / L"displays.v1").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                  OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) return 0;
    uint64_t key{};
    DWORD read{};
    BY_HANDLE_FILE_INFORMATION info{};
    const bool ok = GetFileInformationByHandle(file, &info) && !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
        !info.nFileSizeHigh && info.nFileSizeLow == sizeof(key) &&
        ReadFile(file, &key, sizeof(key), &read, nullptr) && read == sizeof(key);
    CloseHandle(file);
    return ok ? key : 0;
}

bool saveHome(uint64_t before, uint64_t after)
{
    const auto bytes = [](const uint64_t& key) -> std::span<const uint8_t> {
        return key ? std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&key), sizeof(key)) :
                     std::span<const uint8_t>{};
    };
    return preferences::replace(VG_DISPLAYS, bytes(before), bytes(after));
}

HWND panelOf(DWORD pid)
{
    HWND panel{};
    while ((panel = FindWindowExW(nullptr, panel, L"VitraDockPanel", nullptr))) {
        DWORD other{};
        GetWindowThreadProcessId(panel, &other);
        if (pid && pid == other) return panel;
    }
    return nullptr;
}

// Only the intended child inherits a handle to this anonymous mapping. Window
// messages are wake-ups, never proof that another process has stopped.
struct Signals {
    uint64_t key;
    UINT_PTR groupId;
    volatile LONG request; // zero: released, positive: presentation generation, -1: close
    volatile LONG confirmed;
    volatile LONG ready;
    volatile LONG detached; // topology loss, not the user choosing Exit
};

LONG read(volatile LONG& field) { return InterlockedCompareExchange(&field, 0, 0); }

HANDLE startDock(HWND parent, uint64_t key, UINT_PTR generation, HANDLE channel)
{
    wchar_t exe[32768]{}, args[168]{};
    const auto n = GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
    if (!n || n >= ARRAYSIZE(exe)) return nullptr;
    swprintf_s(args, L" --solid --display=%016llx --owner=%llu --group=%llu --channel=%llu",
               key, UINT_PTR(parent), generation, UINT_PTR(channel));
    auto command = L"\"" + std::wstring(exe) + L"\"" + args;
    SIZE_T length{};
    InitializeProcThreadAttributeList(nullptr, 1, 0, &length);
    if (!length) return nullptr;
    std::vector<BYTE> storage(length);
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &length)) return nullptr;
    PROCESS_INFORMATION process{};
    const bool ok = UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                              &channel, sizeof(channel), nullptr, nullptr) &&
        CreateProcessW(exe, command.data(), nullptr, nullptr, TRUE, EXTENDED_STARTUPINFO_PRESENT,
                       nullptr, nullptr, &startup.StartupInfo, &process);
    DeleteProcThreadAttributeList(startup.lpAttributeList);
    if (!ok) return nullptr;
    CloseHandle(process.hThread);
    return process.hProcess;
}

void append(std::wstring& line, const std::wstring& label)
{
    if (!line.empty()) line += L"、";
    line += label;
}
} // namespace

struct Displays::Channel {
    HANDLE mapping{};
    Signals* state{};
    bool open(HANDLE handle)
    {
        if (!handle || handle == INVALID_HANDLE_VALUE) return false;
        state = static_cast<Signals*>(MapViewOfFile(handle, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(Signals)));
        if (!state) return false;
        mapping = handle;
        return true;
    }
    ~Channel() {
        if (state) UnmapViewOfFile(state);
        if (mapping) CloseHandle(mapping);
    }
};

struct Displays::Child {
    std::unique_ptr<Channel> channel;
    HANDLE process{};
    ULONGLONG started{}, retryAt{}, closingAt{};
    bool wanted{}, gaveUp{}, dismissed{};
    unsigned attempts{};
    std::wstring label;
    void release()
    {
        if (process) CloseHandle(process);
        process = nullptr;
        channel.reset();
    }
    ~Child() { release(); }
};

Displays::Displays(Screens screens) : enumerate(screens ? screens : connectedDisplays) {}

HMONITOR resolveScreen(const std::vector<Screen>& screens, uint64_t home, uint64_t satellite)
{
    HMONITOR fallback{};
    for (const auto& screen : screens) {
        if (screen.key == (satellite ? satellite : home)) return screen.handle;
        if (screen.primary) fallback = screen.handle;
    }
    return satellite ? nullptr : fallback;
}

bool Displays::start(HWND owner)
{
    input = owner;
    if (const auto key = displayKey()) {
        wchar_t name[64]{};
        swprintf_s(name, L"Local\\VitraDock-display-%016llx", key);
        instance = CreateMutexW(nullptr, FALSE, name);
        if (!instance || GetLastError() == ERROR_ALREADY_EXISTS) return false;
        HANDLE channel{};
        int count{};
        auto args = CommandLineToArgvW(GetCommandLineW(), &count);
        for (int i = 1; args && i < count; ++i)
            if (std::wstring_view(args[i]).starts_with(L"--owner="))
                parent = reinterpret_cast<HWND>(wcstoull(args[i] + 8, nullptr, 10));
            else if (std::wstring_view(args[i]).starts_with(L"--group="))
                generation = wcstoull(args[i] + 8, nullptr, 10);
            else if (std::wstring_view(args[i]).starts_with(L"--channel="))
                channel = HANDLE(wcstoull(args[i] + 10, nullptr, 10));
        if (args) LocalFree(args);
        DWORD pid{};
        if (!parent || !GetWindowThreadProcessId(parent, &pid) || panelOf(pid) != parent) return false;
        ownerProcess = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!ownerProcess || !generation || UINT_PTR(GetPropW(parent, group)) != generation) return false;
        incoming = std::make_unique<Channel>();
        if (!incoming->open(channel) || incoming->state->key != key ||
            incoming->state->groupId != generation || requested() < 0) return false;
        SetHandleInformation(channel, HANDLE_FLAG_INHERIT, 0);
    } else {
        home = savedHome();
        if (home) {
            generation = GetTickCount64() | 1;
            if (!SetPropW(input, group, HANDLE(generation))) home = 0;
        }
    }
    refresh(false);
    return current != nullptr;
}

bool Displays::configure()
{
    if (displayKey()) return false;
    uint64_t next{};
    if (!home) {
        for (const auto& screen : enumerate())
            if (screen.primary) next = screen.key;
        if (!next) return false;
    }
    if (next) {
        generation = GetTickCount64() | 1;
        if (!SetPropW(input, group, HANDLE(generation))) return false;
    }
    if (!saveHome(home, next)) {
        if (next) RemovePropW(input, group);
        return false;
    }
    if (!next) RemovePropW(input, group);
    home = next;
    refresh(true);
    return true;
}

void Displays::refresh(bool spawn)
{
    const auto screens = enumerate();
    current = resolveScreen(screens, home, displayKey());
    if (parent) {
        // A satellite may notice a short disconnect on its own, after the
        // coordinator has already seen the monitor come back. Its ordinary
        // WM_CLOSE still exits with code zero. Remember why it had to exit.
        if (!current && incoming) InterlockedExchange(&incoming->state->detached, 1);
        return;
    }
    spawnAllowed = spawn;
    for (auto& [key, child] : running) {
        const auto other = resolveScreen(screens, 0, key);
        const bool wanted = home && current && other && other != current;
        if (!wanted) stop(*child);
        if (child->wanted != wanted) {
            child->attempts = 0;
            child->retryAt = 0;
            child->gaveUp = false;
            child->dismissed = false;
        }
        child->wanted = wanted;
    }
    if (!home || !current) return;
    for (const auto& screen : screens) {
        if (screen.handle == current) continue;
        auto& child = running[screen.key];
        if (!child) child = std::make_unique<Child>();
        child->wanted = true;
        child->label = screen.label.empty() ? L"副屏" : screen.label;
    }
}

void Displays::launch(Child& child, uint64_t key)
{
    child.started = GetTickCount64();
    child.closingAt = 0;
    ++child.attempts;
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    const auto mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, sizeof(Signals), nullptr);
    auto channel = std::make_unique<Channel>();
    if (!channel->open(mapping)) {
        if (mapping) CloseHandle(mapping);
        return;
    }
    auto& s = *channel->state;
    s.key = key;
    s.groupId = generation;
    InterlockedExchange(&s.request, active ? round : 0);
    child.process = startDock(input, key, generation, mapping);
    SetHandleInformation(mapping, HANDLE_FLAG_INHERIT, 0);
    if (child.process) child.channel = std::move(channel);
}

bool Displays::connected() const
{
    return current && (!parent || (requested() >= 0 && UINT_PTR(GetPropW(parent, group)) == generation &&
                                   WaitForSingleObject(ownerProcess, 0) == WAIT_TIMEOUT));
}

LONG Displays::requested() const
{
    return incoming && incoming->state ? read(incoming->state->request) : 0;
}

volatile LONG* Displays::cancellation() const
{
    return incoming ? &incoming->state->request : nullptr;
}

void Displays::ready()
{
    if (incoming) InterlockedExchange(&incoming->state->ready, 1);
}

void Displays::acknowledge(LONG request)
{
    if (incoming && request > 0 && requested() == request)
        InterlockedExchange(&incoming->state->confirmed, request);
}

void Displays::releaseWhenStopped(Child& child)
{
    // A rapid second F4 must not erase an unread stop before the satellite's
    // worker or its modal UI loop has run. Only that generation's receipt can
    // release it. Never overwrite the terminal close request or a newer stop.
    auto& s = *child.channel->state;
    const auto request = read(s.request);
    if (request <= 0 || read(s.confirmed) != request ||
        InterlockedCompareExchange(&s.request, 0, request) != request) return;
    if (auto panel = panelOf(GetProcessId(child.process))) PostMessageW(panel, stopForPresentation, 0, 0);
}

void Displays::present(bool enable)
{
    if (parent) {
        if (enable) PostMessageW(parent, stopForPresentation, 0, 0);
        return;
    }
    if (active == enable) return;
    active = enable;
    began = GetTickCount64();
    if (active) round = round >= LONG_MAX ? 1 : round + 1;
    for (const auto& [_, child] : running) {
        if (!child->process || child->closingAt || WaitForSingleObject(child->process, 0) != WAIT_TIMEOUT) continue;
        if (!active) {
            releaseWhenStopped(*child);
            continue;
        }
        auto& state = *child->channel->state;
        InterlockedExchange(&state.confirmed, 0);
        InterlockedExchange(&state.request, round);
        if (auto panel = panelOf(GetProcessId(child->process))) PostMessageW(panel, stopForPresentation, 0, 0);
    }
}

void Displays::stop(Child& child)
{
    if (!child.process || child.closingAt) return;
    child.closingAt = GetTickCount64();
    InterlockedExchange(&child.channel->state->request, -1);
    if (WaitForSingleObject(child.process, 0) == WAIT_TIMEOUT)
        if (auto panel = panelOf(GetProcessId(child.process))) PostMessageW(panel, WM_CLOSE, 0, 0);
    // Keep the handle and mapping. A successor must wait for the kernel to
    // release the previous process's per-monitor mutex.
}

Displays::Report Displays::poll(bool localStopped, bool allowStart)
{
    Report report{};
    if (parent) return report;
    const auto now = GetTickCount64();
    if (active) {
        report.total = 1;
        if (localStopped) ++report.stopped;
        else append(report.pending, L"主 Dock");
    }
    for (auto it = running.begin(); it != running.end();) {
        auto& child = *it->second;
        auto retry = [&] {
            if (child.attempts >= 4) child.gaveUp = true;
            else child.retryAt = now + (250ull << child.attempts);
        };
        if (child.process && WaitForSingleObject(child.process, 0) == WAIT_OBJECT_0) {
            DWORD exitCode{};
            const bool userExit = !child.closingAt && read(child.channel->state->ready) &&
                !read(child.channel->state->detached) &&
                GetExitCodeProcess(child.process, &exitCode) && exitCode == 0;
            child.release();
            if (userExit) child.dismissed = true;
            else if (child.wanted && !child.closingAt) retry();
            child.closingAt = 0;
        }
        if (!child.process && !child.wanted) { it = running.erase(it); continue; }
        // Don't reopen a deliberately closed Dock on an unrelated rescan
        // (unlock, F4 release, another display changing resolution).
        if (child.dismissed) { ++it; continue; }
        if (!child.process && child.wanted && !child.gaveUp && spawnAllowed && allowStart && now >= child.retryAt) {
            launch(child, it->first);
            if (!child.process) retry();
        }
        ++it;
        bool ready = child.process && !child.closingAt && read(child.channel->state->ready);
        if (ready && now >= child.started + 15000) child.attempts = 0;
        if (child.process && !ready && !child.closingAt && now >= child.started + 12000) {
            // A slow or blocked child must really exit before retrying.
            stop(child);
            retry();
        }
        if (child.gaveUp || (child.closingAt && now >= child.closingAt + 2500))
            append(report.unavailable, child.label);
        if (ready) ++report.ready;
        if (!active) {
            if (child.process && !child.closingAt && read(child.channel->state->request) > 0) {
                releaseWhenStopped(child);
                if (read(child.channel->state->request) > 0) append(report.pending, child.label);
            }
            continue;
        }
        ++report.total;
        if (ready && read(child.channel->state->confirmed) == round) ++report.stopped;
        else append(report.pending, child.label);
    }
    report.timeout = !report.pending.empty() && now >= began + 2000;
    return report;
}

std::wstring Displays::Report::text() const
{
    if (!total && !pending.empty())
        return (timeout ? L"退出演示 · 停采超时未确认 " : L"退出演示 · 等待停采 ") + pending;
    if (!total) return unavailable.empty() ? L"" : L"副屏暂不可用 · " + unavailable;
    auto text = L"演示 · 已停采 " + std::to_wstring(stopped) + L"/" + std::to_wstring(total);
    if (!pending.empty()) text += (timeout ? L" · 超时未确认 " : L" · 等待 ") + pending;
    return text;
}

Displays::~Displays()
{
    for (auto& [_, child] : running) stop(*child);
    if (instance) CloseHandle(instance);
    if (ownerProcess) CloseHandle(ownerProcess);
}
} // namespace vitra::dock
