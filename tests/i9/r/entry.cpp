#ifndef VITRA_GUARD_FIXTURE
#error This entry point belongs to the isolated taskbar build.
#endif
#include "e15/i/guard_runtime.h"
#include <string_view>

namespace {
namespace fs = std::filesystem;
namespace guard = vitra::e15::guard;

// The existing guard verifies the owning process's image, creation time,
// session and user. Use a separate instance of this very same test image so
// the simulated Shell stays alive across controlled Dock restarts.
int barProcess(DWORD parent)
{
    guard::Handle owner(OpenProcess(SYNCHRONIZE, FALSE, parent));
    if (!owner) return 1;
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = guard::primaryClass;
    if (!RegisterClassW(&wc)) return 1;
    HWND bar = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"", WS_POPUP,
                              -32000, -32000, 16, 8, nullptr, nullptr, wc.hInstance, nullptr);
    if (!bar || !SetPropW(bar, L"VitraFixtureFlags", HANDLE(UINT_PTR(3))) ||
        !SetPropW(bar, L"VitraFixtureWorkspace", HANDLE(UINT_PTR(1)))) return 1;
    ShowWindow(bar, SW_SHOWNOACTIVATE);
    while (IsWindow(bar)) {
        auto wake = MsgWaitForMultipleObjects(1, &owner.value, FALSE, INFINITE, QS_ALLINPUT);
        if (wake == WAIT_OBJECT_0) break;
        if (wake != WAIT_OBJECT_0 + 1) return 1;
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    }
    return 0;
}

bool isolated(PCWSTR variable, std::wstring_view prefix)
{
    wchar_t value[MAX_PATH]{};
    const auto n = GetEnvironmentVariableW(variable, value, ARRAYSIZE(value));
    if (!n || n >= ARRAYSIZE(value)) return false;
    const fs::path dir(value);
    const auto props = GetFileAttributesW(value);
    return props != INVALID_FILE_ATTRIBUTES && (props & FILE_ATTRIBUTE_DIRECTORY) &&
           !(props & FILE_ATTRIBUTE_REPARSE_POINT) && dir.filename().native().starts_with(prefix) &&
           dir.parent_path() == fs::canonical(fs::current_path());
}
} // namespace

extern "C" int32_t __cdecl vg_fixture_guard_entry(VgShellPlan plan)
{
    try {
        // All other synthetic tests keep their normal shell-disabled path.
        if (!GetEnvironmentVariableW(L"VITRA_GUARD_TEMP", nullptr, 0)) return -1;
        if (!isolated(L"VITRA_GUARD_TEMP", L"VitraGuard-")) return 1;
        int count{};
        auto args = CommandLineToArgvW(GetCommandLineW(), &count);
        if (!args) return 1;
        struct Free { wchar_t** p; ~Free() { LocalFree(p); } } free{args};
        const std::wstring_view role(count == 2 ? args[1] : L"");
        constexpr std::wstring_view testBar = L"--vitra-fixture-bar=";
        if (role.starts_with(testBar)) return barProcess(wcstoul(args[1] + testBar.size(), nullptr, 10));
        if (!isolated(L"LOCALAPPDATA", L"VitraInstance-") && !isolated(L"LOCALAPPDATA", L"cycle-")) return 1;
        guard::Snapshot target{};
        if (!guard::collect(target)) return 1;
        if (!role.starts_with(L"--vitra-guard=")) return vg_guard_entry(plan);
        const auto bar = target.bars[0].hwnd;
        const auto pid = HANDLE(UINT_PTR(GetCurrentProcessId()));
        if (!SetPropW(bar, L"VitraFixtureGuardPid", pid)) return 1;
        const auto code = vg_guard_entry(plan);
        if (GetPropW(bar, L"VitraFixtureGuardPid") == pid) RemovePropW(bar, L"VitraFixtureGuardPid");
        return code;
    } catch (...) {
        return 1;
    }
}
