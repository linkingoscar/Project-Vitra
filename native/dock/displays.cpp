// ConnectedDisplays and ResolveDisplay adapted from Atrium Desktop 8fda9ca,
// native/core/shell/displays.cpp, MIT. Copyright (c) 2026 wynter-yaxley
// and Atrium Desktop contributors.
#include "displays.h"
#include "profile_directory.h"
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
        list.push_back({monitor, keyFor(id), (info.dwFlags & MONITORINFOF_PRIMARY) != 0});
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

bool saveHome(uint64_t key)
{
    const auto dir = profileDirectory();
    if (dir.empty()) return false;
    const auto path = dir / L"displays.v1";
    if (!key) return DeleteFileW(path.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND;
    const auto temp = dir / (L"displays-" + std::to_wstring(GetCurrentProcessId()) + L".tmp");
    auto file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written{};
    const bool ok = WriteFile(file, &key, sizeof(key), &written, nullptr) && written == sizeof(key) &&
        FlushFileBuffers(file);
    CloseHandle(file);
    if (ok && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(temp.c_str());
    return false;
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

HANDLE startDock(HWND parent, uint64_t key, UINT_PTR generation)
{
    wchar_t exe[32768]{}, args[128]{};
    const auto n = GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
    if (!n || n >= ARRAYSIZE(exe)) return nullptr;
    swprintf_s(args, L" --solid --display=%016llx --owner=%llu --group=%llu", key, UINT_PTR(parent), generation);
    auto command = L"\"" + std::wstring(exe) + L"\"" + args;
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process))
        return nullptr;
    CloseHandle(process.hThread);
    return process.hProcess;
}
} // namespace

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
        int count{};
        auto args = CommandLineToArgvW(GetCommandLineW(), &count);
        for (int i = 1; args && i < count; ++i)
            if (std::wstring_view(args[i]).starts_with(L"--owner="))
                parent = reinterpret_cast<HWND>(wcstoull(args[i] + 8, nullptr, 10));
            else if (std::wstring_view(args[i]).starts_with(L"--group="))
                generation = wcstoull(args[i] + 8, nullptr, 10);
        if (args) LocalFree(args);
        DWORD pid{};
        if (!parent || !GetWindowThreadProcessId(parent, &pid) || panelOf(pid) != parent) return false;
        ownerProcess = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!ownerProcess || !generation || UINT_PTR(GetPropW(parent, group)) != generation) return false;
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
        for (const auto& screen : connectedDisplays())
            if (screen.primary) next = screen.key;
        if (!next) return false;
    }
    if (next) {
        generation = GetTickCount64() | 1;
        if (!SetPropW(input, group, HANDLE(generation))) return false;
    }
    if (!saveHome(next)) {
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
    const auto screens = connectedDisplays();
    current = resolveScreen(screens, home, displayKey());
    if (displayKey()) return;
    for (auto it = running.begin(); it != running.end();) {
        const auto other = resolveScreen(screens, 0, it->first);
        if (!home || !other || current == other || WaitForSingleObject(it->second, 0) != WAIT_TIMEOUT) {
            auto key = it++->first;
            stop(key);
        } else ++it;
    }
    if (!spawn || !home || !current) return;
    for (const auto& screen : screens) {
        if (screen.handle == current || running.contains(screen.key)) continue;
        if (auto handle = startDock(input, screen.key, generation)) running.emplace(screen.key, handle);
    }
}

bool Displays::connected() const
{
    return current && (!parent || (UINT_PTR(GetPropW(parent, group)) == generation &&
                                   WaitForSingleObject(ownerProcess, 0) == WAIT_TIMEOUT));
}

void Displays::present()
{
    if (parent) {
        PostMessageW(parent, stopForPresentation, 0, 0);
        return;
    }
    for (const auto& [_, process] : running)
        if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT)
            if (auto panel = panelOf(GetProcessId(process))) PostMessageW(panel, stopForPresentation, 0, 0);
}

void Displays::stop(uint64_t key)
{
    const auto process = running.at(key);
    if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT)
        if (auto panel = panelOf(GetProcessId(process))) PostMessageW(panel, WM_CLOSE, 0, 0);
    CloseHandle(process);
    running.erase(key);
}

Displays::~Displays()
{
    while (!running.empty()) stop(running.begin()->first);
    if (instance) CloseHandle(instance);
    if (ownerProcess) CloseHandle(ownerProcess);
}
} // namespace vitra::dock
