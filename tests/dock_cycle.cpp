// End-to-end fixture. Only the controller and its synthetic Dock own test
// windows. There is no desktop capture, pointer injection or permanent pin.
#include <windows.h>
#include <wincrypt.h>
#include <dpapi.h>
#include <dwmapi.h>
#include "dock_fixture_model.h"
#include "material_editor.h"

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
    BYTE purpose[] = "Vitra:Dock:2";
    DATA_BLOB entropy{sizeof(purpose) - 1, purpose};
    DATA_BLOB data{static_cast<DWORD>(record.size()), reinterpret_cast<BYTE*>(record.data())}, cipher{};
    require(CryptProtectData(&data, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &cipher),
            "could not protect fixture profile");
    std::string result("VITRA2\0", 7);
    result.append(reinterpret_cast<const char*>(cipher.pbData), cipher.cbData);
    LocalFree(cipher.pbData);
    return result;
}

struct Profile {
    fs::path folder, launcher;
    ~Profile()
    {
        if (!launcher.empty()) DeleteFileW(launcher.c_str());
        const auto settings = folder / L"Vitra";
        DeleteFileW((settings / L"dock-v1.txt").c_str());
        DeleteFileW((settings / L"dock-materials.json").c_str());
        DeleteFileW((settings / L"dock-materials.json.lock").c_str());
        RemoveDirectoryW(settings.c_str());
        RemoveDirectoryW(folder.c_str());
    }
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

void exercise(const wchar_t* executable, bool grouped)
{
    require(fs::path(executable).filename() == L"VitraDockSynthetic.exe", "unexpected test executable");
    const auto directory = fs::current_path() / (L"cycle-" + std::to_wstring(GetCurrentProcessId()) +
                                                L"-" + std::to_wstring(GetTickCount64()));
    require(fs::create_directory(directory), "could not isolate settings");
    Profile cleanup{directory};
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
        std::array<HWND, 3> handles{};
        ~Fixture() {
            for (auto hwnd : handles) if (IsWindow(hwnd)) {
                dock_fixture::setModel(hwnd, {});
                DestroyWindow(hwnd);
            }
        }
    } group;
    auto& windows = group.handles;
    for (int i = 0; i != 3; ++i) {
        auto& window = windows[i];
        const wchar_t title[]{L'V', wchar_t(L'A' + i), 0};
        window = CreateWindowExW(WS_EX_APPWINDOW, wc.lpszClassName, title, WS_OVERLAPPEDWINDOW,
            40 + i * 42, 50 + i * 36, 260, 150, nullptr, nullptr, wc.hInstance, nullptr);
        require(window != nullptr, "fixture window");
        if (!grouped)
            require(dock_fixture::setModel(window, L"Vitra.Fixture.Cycle"), "could not mark test group");
        // CTest may pass SW_HIDE in STARTUPINFO, overriding the first
        // ShowWindow call. Explicitly show each controlled top-level window.
        require(SetWindowPos(window, HWND_TOP, 0, 0, 0, 0,
                             SWP_SHOWWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE) &&
                IsWindowVisible(window), "fixture window hidden");
    }
    SetForegroundWindow(windows[0]);

    Child dock;
    STARTUPINFOW start{sizeof(start)};
    std::wstring command = L"\"" + std::wstring(executable) + L"\" --solid";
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
    const auto first = windows[0];
    SetForegroundWindow(first);
    dock.wait([&] { return GetForegroundWindow() == first; }, "fixture did not obtain foreground");
    dock.wait([&] { return GetPropW(panel, L"TestCyclePin") != nullptr; }, "fixture pin was not restored");
    const auto observed = [&] { return reinterpret_cast<UINT_PTR>(GetPropW(panel, L"TestCyclePin")); };
    try {
        dock.wait([&] { return observed() == 4; }, "fixture pin did not match three windows");
    } catch (...) {
        std::fprintf(stderr, "cycle: fixture match count=%zu\n", observed() ? observed() - 1 : 0);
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
            std::fprintf(stderr, "cycle click=%u foregroundChanged=%d panelActive=%d pumping=%d menu=%d observed=%zu tokenChanged=%d\n",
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
    require((grouped || dock_fixture::setModel(second, {})) && DestroyWindow(second), "could not remove next target");
    for (auto& hwnd : windows) if (hwnd == second) hwnd = nullptr;
    dock.wait([&] { return GetForegroundWindow() == first && token(2); }, "closed window retained in ring");
    require(click(2) == third && click(2) == first, "cycle did not skip closed window");

    require(AllowSetForegroundWindow(dock.info.dwProcessId), "failed menu focus grant");
    post(panel, WM_RBUTTONUP, 0, point);
    HWND menu{};
    dock.wait([&] {
        menu = dock.visible(L"VitraDockMenu");
        if (!menu || GetWindow(menu, GW_OWNER) != panel) return false;
        const auto thread = GetWindowThreadProcessId(menu, nullptr);
        GUITHREADINFO info{sizeof(info)};
        return thread && GetGUIThreadInfo(thread, &info) && info.hwndCapture == menu;
    }, "secondary click lost the window chooser");
    post(menu, WM_KEYDOWN, VK_ESCAPE, 0);
    dock.wait([&] { return !IsWindowVisible(menu); }, "chooser did not close");
    if (grouped) {
        using Editor = vitra::MaterialEditor;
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
    }
    require(!GetPropW(panel, L"TestConsentRequests"), "unexpected capture request");
    post(panel, WM_CLOSE, 0, 0);
    DWORD code{};
    require(WaitForSingleObject(dock.info.hProcess, 5000) == WAIT_OBJECT_0 &&
            GetExitCodeProcess(dock.info.hProcess, &code) && !code, "unclean Dock exit");
    std::ifstream after(file, std::ios::binary);
    using Reader = std::istreambuf_iterator<char>;
    require(std::string(Reader(after), Reader{}) == profile, "cycle mutated the profile");
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    if (argc != 2) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
    try {
        exercise(argv[1], false);
        std::puts("Dock cycle: live three-window ring, close, chooser and unchanged profile passed");
        exercise(argv[1], true);
        std::puts("Dock grouping: Rust launcher hints, native window cycling and chooser passed");
    } catch (const fs::filesystem_error&) {
        std::fputs("Dock cycle: could not prepare isolated profile\n", stderr);
        return 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Dock cycle: %s\n", e.what());
        return 1;
    }
}
