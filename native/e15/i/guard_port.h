#pragma once
// The fixture build has no system taskbar or AppBar operation. It talks only
// to a private window belonging to the exact test image. The shipping build
// never reads a test token, a command-line window, or a journal path.
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wincrypt.h>
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace vitra::e15::guard {

struct Handle {
    HANDLE value{};
    ~Handle() { reset(); }
    Handle() = default;
    explicit Handle(HANDLE h) : value(h) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    explicit operator bool() const { return value && value != INVALID_HANDLE_VALUE; }
    void reset(HANDLE h = nullptr) { if (*this) CloseHandle(value); value = h; }
};

inline std::wstring ownImage()
{
    std::wstring path(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
    if (!n || n >= path.size()) return {};
    path.resize(n);
    return path;
}

inline bool imageIs(HANDLE process, const std::wstring& expected)
{
    std::wstring path(32768, L'\0');
    DWORD n = DWORD(path.size());
    return !expected.empty() && QueryFullProcessImageNameW(process, 0, path.data(), &n) &&
        CompareStringOrdinal(expected.c_str(), -1, path.c_str(), -1, TRUE) == CSTR_EQUAL;
}

inline uint64_t birth(HANDLE process)
{
    FILETIME start{}, end{}, kernel{}, user{};
    if (!GetProcessTimes(process, &start, &end, &kernel, &user)) return 0;
    return uint64_t(start.dwHighDateTime) << 32 | start.dwLowDateTime;
}

inline bool sameUser(HANDLE peer)
{
    struct Identity {
        alignas(TOKEN_USER) BYTE bytes[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
        PSID read(HANDLE process)
        {
            Handle token;
            DWORD needed{};
            if (!OpenProcessToken(process, TOKEN_QUERY, &token.value) ||
                !GetTokenInformation(token.value, TokenUser, bytes, sizeof(bytes), &needed)) return nullptr;
            return reinterpret_cast<TOKEN_USER*>(bytes)->User.Sid;
        }
    } current, remote;
    const auto a = current.read(GetCurrentProcess()), b = remote.read(peer);
    return a && b && EqualSid(a, b);
}

inline DWORD pidOf(HWND window)
{
    DWORD pid{};
    if (window) GetWindowThreadProcessId(window, &pid);
    return pid;
}

inline bool classIs(HWND window, const wchar_t* expected)
{
    wchar_t type[80]{};
    return GetClassNameW(window, type, ARRAYSIZE(type)) && !wcscmp(type, expected);
}

inline DWORD session()
{
    DWORD id{};
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &id)) return 0;
#ifdef VITRA_GUARD_FIXTURE
    // CI can run the synthetic bar on the non-interactive service desktop.
    ++id;
#endif
    return id;
}

#ifdef VITRA_GUARD_FIXTURE
inline constexpr auto primaryClass = L"VitraGuardFixtureBar";
inline constexpr auto leaseName = L"Local\\VitraFixtureI8-Lease";
inline constexpr auto emergencyName = L"Local\\VitraFixtureI8-Recover";
inline constexpr auto restoredName = L"Local\\VitraFixtureI8-Restored";
inline constexpr auto heartbeatLimit = 2200ull;
inline HWND primary()
{
    wchar_t text[32]{};
    if (!GetEnvironmentVariableW(L"VITRA_GUARD_BAR", text, ARRAYSIZE(text))) return nullptr;
    HWND bar = HWND(wcstoull(text, nullptr, 10));
    return classIs(bar, primaryClass) ? bar : nullptr;
}
#else
inline constexpr auto primaryClass = L"Shell_TrayWnd";
inline constexpr auto leaseName = L"Local\\Vitra-Shell-Owner-v1";
inline constexpr auto emergencyName = L"Local\\Vitra-Shell-Restore-v1";
inline constexpr auto restoredName = L"Local\\Vitra-Shell-Restored-v1";
inline constexpr auto heartbeatLimit = 15000ull;
inline HWND primary() { return FindWindowW(primaryClass, nullptr); }
#endif

struct Bar {
    HWND hwnd{};
    DWORD visible{};
    bool operator==(const Bar&) const = default;
};
struct Snapshot {
    uint64_t schema{0x32524c4853415456ull}, generation{}, explorer{};
    DWORD sessionId{}, pid{}, count{}, original{}, target{}, hide{};
    // Write-ahead ownership. Unarmed fields in a preflight record cannot
    // authorize any recovery, even if a third party picked our target.
    DWORD autoArmed{}, barsArmed{};
    std::array<Bar, 32> bars{};
    bool operator==(const Snapshot&) const = default;
};

inline bool current(const Snapshot& s)
{
    if (!s.pid || !s.count || s.count > s.bars.size() || !s.sessionId || s.sessionId != session() ||
        !s.explorer || s.bars[0].hwnd != primary() || pidOf(s.bars[0].hwnd) != s.pid) return false;
    Handle proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, s.pid));
    if (!proc || birth(proc.value) != s.explorer || !sameUser(proc.value)) return false;
#ifdef VITRA_GUARD_FIXTURE
    return imageIs(proc.value, ownImage());
#else
    wchar_t root[MAX_PATH]{};
    const auto n = GetWindowsDirectoryW(root, ARRAYSIZE(root));
    return pidOf(GetShellWindow()) == s.pid && n && n < ARRAYSIZE(root) &&
           imageIs(proc.value, std::wstring(root) + L"\\explorer.exe");
#endif
}

inline bool validBar(const Snapshot& s, DWORD index)
{
    if (index >= s.count) return false;
    const auto hwnd = s.bars[index].hwnd;
    return pidOf(hwnd) == s.pid && classIs(hwnd, index ? L"Shell_SecondaryTrayWnd" : primaryClass);
}

#ifdef VITRA_GUARD_FIXTURE
inline void countWrite(HWND bar)
{
    const auto value = UINT_PTR(GetPropW(bar, L"VitraFixtureWrites"));
    SetPropW(bar, L"VitraFixtureWrites", HANDLE(value + 1));
}
#endif

// ABM_GETSTATE may legitimately return zero. Bound the responsiveness
// probe and validate the first receiver separately from the AppBar call.
inline std::optional<DWORD> flags(const Snapshot& s, std::optional<DWORD> desired = {})
{
    if (!current(s)) return {};
    const auto hwnd = s.bars[0].hwnd;
#ifdef VITRA_GUARD_FIXTURE
    if (desired) {
        countWrite(hwnd);
        if (GetPropW(hwnd, L"VitraFixtureRejectWrite") ||
            !SetPropW(hwnd, L"VitraFixtureFlags", HANDLE(UINT_PTR(*desired + 1)))) return {};
        if (!GetPropW(hwnd, L"VitraFixtureFreezeWorkspace"))
            SetPropW(hwnd, L"VitraFixtureWorkspace", HANDLE(UINT_PTR((*desired & 1u) + 1)));
    }
    const auto value = UINT_PTR(GetPropW(hwnd, L"VitraFixtureFlags"));
    if (!value || value > 4) return {};
    return DWORD(value - 1);
#else
    DWORD_PTR reply{};
    if (!SendMessageTimeoutW(hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 300, &reply) ||
        !current(s)) return {};
    APPBARDATA data{sizeof(data)};
    data.hWnd = hwnd;
    if (desired) {
        data.lParam = *desired;
        SHAppBarMessage(ABM_SETSTATE, &data);
        if (!current(s)) return {};
    }
    const auto value = SHAppBarMessage(ABM_GETSTATE, &data);
    if (value > 3) return {};
    return DWORD(value);
#endif
}

inline bool collect(Snapshot& s)
{
    const HWND bar = primary();
    s.pid = pidOf(bar);
    if (!s.pid) return false;
    Handle proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, s.pid));
    if (!proc || !(s.explorer = birth(proc.value))) return false;
    s.sessionId = session();
    s.bars[0] = {bar, DWORD(IsWindowVisible(bar) != FALSE)};
    s.count = 1;
    if (!current(s)) return false;
#ifndef VITRA_GUARD_FIXTURE
    HWND other{};
    while ((other = FindWindowExW(nullptr, other, L"Shell_SecondaryTrayWnd", nullptr))) {
        if (pidOf(other) != s.pid || s.count == s.bars.size()) return false;
        s.bars[s.count++] = {other, DWORD(IsWindowVisible(other) != FALSE)};
    }
#endif
    return true;
}

inline bool sameBars(const Snapshot& s)
{
    Snapshot live{};
    if (!collect(live) || live.pid != s.pid || live.explorer != s.explorer || live.count != s.count ||
        live.bars[0].hwnd != s.bars[0].hwnd) return false;
    for (DWORD i = 1; i < s.count; ++i) if (!validBar(s, i)) return false;
    return true;
}

inline bool visible(const Snapshot& s, DWORD index, bool show)
{
    if (!current(s) || !validBar(s, index)) return false;
    HWND bar = s.bars[index].hwnd;
    if (!!IsWindowVisible(bar) != show) {
#ifdef VITRA_GUARD_FIXTURE
        countWrite(bar);
#endif
        if (!ShowWindowAsync(bar, show ? SW_SHOWNOACTIVATE : SW_HIDE)) return false;
        const auto until = GetTickCount64() + 350;
        while (!!IsWindowVisible(bar) != show && GetTickCount64() < until) Sleep(10);
    }
    return validBar(s, index) && !!IsWindowVisible(bar) == show;
}

// Never write rcWork directly. Explorer can retain a thin auto-hide edge.
// Verify the reservation on the taskbar edge separately from ABM_GETSTATE.
inline bool workspaceMatches(const Snapshot& s, bool autoHide)
{
#ifdef VITRA_GUARD_FIXTURE
    return current(s) && UINT_PTR(GetPropW(s.bars[0].hwnd, L"VitraFixtureWorkspace")) ==
                         UINT_PTR(autoHide ? 2 : 1);
#else
    for (DWORD i = 0; i < s.count; ++i) {
        if (!validBar(s, i)) return false;
        const auto hwnd = s.bars[i].hwnd;
        MONITORINFO info{sizeof(info)};
        RECT bar{};
        if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &info) ||
            !GetWindowRect(hwnd, &bar)) return false;
        const auto& rc = info.rcMonitor;
        const auto& work = info.rcWork;
        const bool horizontal = bar.right - bar.left > bar.bottom - bar.top;
        const auto gap = horizontal ?
            (bar.top < rc.top + (rc.bottom - rc.top) / 2 ? work.top - rc.top : rc.bottom - work.bottom) :
            (bar.left < rc.left + (rc.right - rc.left) / 2 ? work.left - rc.left : rc.right - work.right);
        if (gap < 0 || (gap <= 4) != autoHide) return false;
    }
    return true;
#endif
}

inline bool released(const Snapshot& s) { return workspaceMatches(s, true); }
} // namespace vitra::e15::guard
