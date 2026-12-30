// Check native window state only. The production executable never receives consent.
#include <windows.h>

#include <cstdio>
#include <cwchar>
#include <stdexcept>
#include <string>

namespace {

void require(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

template<class Predicate>
void waitFor(Predicate ready, const char* message, ULONGLONG timeout = 5000)
{
    const auto end = GetTickCount64() + timeout;
    while (!ready()) {
        require(GetTickCount64() < end, message);
        Sleep(10);
    }
}

HWND findWindow(DWORD pid, const wchar_t* type, const wchar_t* title = nullptr)
{
    HWND window = nullptr;
    while ((window = FindWindowExW(nullptr, window, type, title))) {
        DWORD owner{};
        GetWindowThreadProcessId(window, &owner);
        if (pid == owner && IsWindowVisible(window)) return window;
    }
    return nullptr;
}

void acceptSyntheticPrompt(DWORD syntheticPid)
{
    std::puts("Waiting for the synthetic host to ask for consent");
    HWND dialog{}, yes{};
    waitFor([&] {
        dialog = findWindow(syntheticPid, L"#32770", L"Vitra Glass");
        return dialog && (yes = GetDlgItem(dialog, IDYES)) != nullptr;
    }, "missing synthetic consent prompt");
    require(PostMessageW(dialog, WM_COMMAND, MAKEWPARAM(IDYES, BN_CLICKED),
                         reinterpret_cast<LPARAM>(yes)) != FALSE, "synthetic consent failed");
}

RECT bounds(HWND hwnd)
{
    RECT r{};
    require(GetWindowRect(hwnd, &r) != FALSE, "window disappeared");
    return r;
}

void send(HWND hwnd, UINT message, WPARAM w, LPARAM l)
{
    require(SendMessageTimeoutW(hwnd, message, w, l, SMTO_ABORTIFHUNG | SMTO_BLOCK, 2000, nullptr) != 0,
            "window message timed out");
}

void exercise(HWND panel, DWORD syntheticPid)
{
    const int dpi = GetDpiForWindow(panel);
    const RECT start = bounds(panel);
    const int x = (start.right - start.left) / 2, y = (start.bottom - start.top) / 2;
    send(panel, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y));
    send(panel, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x + 28, y + 14));
    send(panel, WM_LBUTTONUP, 0, MAKELPARAM(x, y));
    RECT moved = bounds(panel);
    RECT expected = start;
    OffsetRect(&expected, 28, 14);
    if (!EqualRect(&expected, &moved))
        std::fprintf(stderr, "Drag delta %ld,%ld size %ldx%ld dpi=%d, expected 28,14\n",
                     moved.left - start.left, moved.top - start.top, moved.right - moved.left,
                     moved.bottom - moved.top, dpi);
    require(EqualRect(&expected, &moved) != FALSE, "drag did not translate panel");

    send(panel, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), MAKELPARAM(moved.left + x, moved.top + y));
    const RECT zoomed = bounds(panel);
    require(zoomed.right - zoomed.left < moved.right - moved.left &&
            zoomed.bottom - zoomed.top < moved.bottom - moved.top, "wheel did not resize panel");
    if (!syntheticPid) return;

    constexpr auto surfaceClass = L"VitraDesktopSurface";
    expected = zoomed;
    const int inset = MulDiv(18, dpi, 96);
    InflateRect(&expected, inset, inset);
    auto aligned = [&] {
        const auto surface = findWindow(syntheticPid, surfaceClass);
        if (!surface) return false;
        const RECT actual = bounds(surface);
        return EqualRect(&actual, &expected) != FALSE;
    };
    waitFor(aligned, "composition surface did not follow input bounds");
    const auto center = MAKELPARAM((zoomed.right - zoomed.left) / 2, (zoomed.bottom - zoomed.top) / 2);
    send(panel, WM_LBUTTONDBLCLK, MK_LBUTTON, center);
    waitFor(aligned, "surface lost on material change");
    send(panel, WM_RBUTTONUP, 0, center);
    require(!findWindow(syntheticPid, surfaceClass), "pause left the old frame visible");

    require(PostMessageW(panel, WM_KEYDOWN, '1', 0) != FALSE, "retry key failed");
    acceptSyntheticPrompt(syntheticPid);
    waitFor(aligned, "missing second synthetic session");
    waitFor([&] { return !findWindow(syntheticPid, surfaceClass); },
            "simulated capture loss left the old frame visible", 2200);
    require(IsWindowVisible(panel) != FALSE, "capture loss also hid the fallback");
}

void run(const wchar_t* path, bool synthetic)
{
    const wchar_t* file = std::wcsrchr(path, L'\\');
    if (!file) file = std::wcsrchr(path, L'/');
    require(lstrcmpiW(file ? file + 1 : path, synthetic ? L"VitraGlassSynthetic.exe" : L"VitraGlass.exe") == 0,
            "unexpected desktop test binary");
    std::wstring command = L"\"" + std::wstring(path) + L"\"";
    if (!synthetic) command += L" --solid";
    STARTUPINFOW startup{sizeof(STARTUPINFOW)};
    PROCESS_INFORMATION child{};
    require(CreateProcessW(path, command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                           nullptr, &startup, &child) != FALSE, "desktop panel startup failed");
    CloseHandle(child.hThread);
    try {
        if (synthetic) acceptSyntheticPrompt(child.dwProcessId);
        HWND panel{};
        waitFor([&] { return (panel = findWindow(child.dwProcessId, L"VitraDesktopPanel")) != nullptr; },
                "missing input panel");
        if (synthetic) {
            waitFor([&] { return findWindow(child.dwProcessId, L"VitraDesktopSurface"); },
                    "missing initial synthetic presentation");
            std::puts("Synthetic desktop surface presented");
            DWORD affinity{};
            // Windows only exposes affinity for some window styles.
            if (GetWindowDisplayAffinity(panel, &affinity))
                require(affinity == WDA_EXCLUDEFROMCAPTURE, "input panel not excluded");
        } else {
            require(!findWindow(child.dwProcessId, L"VitraDesktopSurface"), "solid mode showed glass");
        }
        exercise(panel, synthetic ? child.dwProcessId : 0);
        require(PostMessageW(panel, WM_CLOSE, 0, 0) != FALSE, "WM_CLOSE failed");
        DWORD code{};
        require(WaitForSingleObject(child.hProcess, 5000) == WAIT_OBJECT_0 &&
                GetExitCodeProcess(child.hProcess, &code) && code == 0, "unclean desktop panel exit");
        CloseHandle(child.hProcess);
    } catch (...) {
        const auto panel = findWindow(child.dwProcessId, L"VitraDesktopPanel");
        const auto dialog = findWindow(child.dwProcessId, L"#32770");
        wchar_t state[96]{};
        if (panel) GetWindowTextW(panel, state, ARRAYSIZE(state));
        char utf8[384]{};
        WideCharToMultiByte(CP_UTF8, 0, state, -1, utf8, sizeof(utf8), nullptr, nullptr);
        std::fprintf(stderr, "Panel visible=%d state=%s prompt=%d yes=%d\n", panel != nullptr,
                     utf8, dialog != nullptr, dialog && GetDlgItem(dialog, IDYES));
        TerminateProcess(child.hProcess, 1);
        CloseHandle(child.hProcess);
        throw;
    }
}

} // namespace

int wmain(int argc, wchar_t** argv)
{
    if (argc != 3) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try {
        run(argv[1], false);
        std::puts("Production solid mode moved, resized and closed without consent");
        run(argv[2], true);
        std::puts("Synthetic presentation, alignment, pause, re-consent and capture loss passed");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Desktop window: %s\n", e.what());
        return 1;
    }
}
