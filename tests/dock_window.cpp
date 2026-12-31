// Inspect our own windows only. Synthetic pinning uses a link-time picker
// for the test executable. No screenshots, launcher clicks or OS prompts.
#include <windows.h>
#include <wtsapi32.h>
#include "bar.h"
#include "visuals.h"
#include <wincrypt.h>
#include <dpapi.h>

#pragma comment(lib, "crypt32.lib")

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <source_location>
#include <stdexcept>
#include <string>

namespace {

void require(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

template<class Predicate>
void waitFor(HANDLE child, Predicate ready, const char* message)
{
    const auto deadline = GetTickCount64() + 6000;
    while (!ready()) {
        require(GetTickCount64() < deadline, message);
        require(WaitForSingleObject(child, 15) == WAIT_TIMEOUT, "Dock exited early");
    }
}

HWND visible(DWORD pid, const wchar_t* type)
{
    HWND result{};
    while ((result = FindWindowExW(nullptr, result, type, nullptr))) {
        DWORD owner{};
        GetWindowThreadProcessId(result, &owner);
        if (owner == pid && IsWindowVisible(result)) return result;
    }
    return nullptr;
}

RECT bounds(HWND window)
{
    RECT rect{};
    require(GetWindowRect(window, &rect) && !IsRectEmpty(&rect), "invalid window bounds");
    return rect;
}

bool contains(RECT area, RECT rect)
{
    return area.left <= rect.left && area.right >= rect.right &&
           area.top <= rect.top && area.bottom >= rect.bottom;
}

void excluded(HWND window)
{
    // Windows only exposes affinity to the caller for some window styles.
    DWORD affinity{};
    if (GetWindowDisplayAffinity(window, &affinity))
        require(affinity == WDA_EXCLUDEFROMCAPTURE, "Dock layer not excluded");
}

void send(HWND window, UINT message, WPARAM w, LPARAM l,
          const std::source_location site = std::source_location::current())
{
    SetLastError(ERROR_SUCCESS);
    if (!SendMessageTimeoutW(window, message, w, l, SMTO_ABORTIFHUNG | SMTO_BLOCK, 2000, nullptr)) {
        const auto error = GetLastError();
        std::fprintf(stderr, "Dock message 0x%04x at line %u failed, Win32=%lu\n", message,
                     unsigned(site.line()), error);
        throw std::runtime_error("Dock message timed out");
    }
}

void queueSettings(HWND panel)
{
    // The controller posts its scene before committing the profile. Seeing
    // the file does not mean that the UI has applied the posted layout yet.
    // Synchronous cross-process sends can run *inside* that layout. Queue
    // both keys behind it, as normal keyboard input would be delivered.
    // Apps also avoids launching a tile if focus is unexpectedly redirected.
    require(PostMessageW(panel, WM_KEYDOWN, VK_END, 0) &&
            PostMessageW(panel, WM_KEYDOWN, VK_APPS, 0), "could not queue settings keys");
}

bool hasCapture(HWND window)
{
    const auto thread = GetWindowThreadProcessId(window, nullptr);
    GUITHREADINFO info{sizeof(info)};
    return thread && GetGUIThreadInfo(thread, &info) && info.hwndCapture == window;
}

bool readyMenu(HWND popup, HWND panel)
{
    // Menu::show sets capture after making the popup visible and taking focus.
    return popup && GetWindow(popup, GW_OWNER) == panel && hasCapture(popup);
}

void chooseSetting(const PROCESS_INFORMATION& child, HWND panel, int upFromQuit)
{
    queueSettings(panel);
    HWND menu{};
    waitFor(child.hProcess, [&] {
        menu = visible(child.dwProcessId, L"VitraDockMenu");
        return readyMenu(menu, panel);
    }, "settings menu did not open");
    // Optional page navigation precedes the fixed entries. Count from Quit.
    send(menu, WM_KEYDOWN, VK_END, 0);
    for (int i = 0; i < upFromQuit; ++i) send(menu, WM_KEYDOWN, VK_UP, 0);
    send(menu, WM_KEYDOWN, VK_RETURN, 0);
}

// Allow the controller to atomically replace settings during polling.
std::string prefix(const std::filesystem::path& path)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    char bytes[2048]{};
    DWORD n{};
    const auto ok = ReadFile(file, bytes, sizeof(bytes), &n, nullptr);
    CloseHandle(file);
    return ok ? std::string(bytes, n) : std::string{};
}

void makeIcon(const std::filesystem::path& file)
{
    Gdiplus::GdiplusStartupInput options;
    ULONG_PTR token{};
    require(Gdiplus::GdiplusStartup(&token, &options, nullptr) == Gdiplus::Ok, "start fixture encoder");
    // Same local GDI+ PNG encoder as the launcher and single-icon fixtures.
    constexpr CLSID png{0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
    {
        Gdiplus::Bitmap bitmap(32, 32, PixelFormat32bppARGB);
        {
            Gdiplus::Graphics canvas(&bitmap);
            canvas.Clear(Gdiplus::Color(255, 234, 76, 21));
        }
        require(bitmap.Save(file.c_str(), &png) == Gdiplus::Ok, "write fixture icon");
    }
    Gdiplus::GdiplusShutdown(token);
}

bool iconSnapshot(const std::filesystem::path& profile, bool custom)
{
    auto bytes = prefix(profile / L"Vitra" / L"icons.v1");
    if (bytes.empty()) return false;
    DATA_BLOB input{DWORD(bytes.size()), reinterpret_cast<BYTE*>(bytes.data())}, output{};
    if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output))
        return false;
    std::wstring expected = L"VitraIcons1";
    if (custom) {
        expected.push_back(0);
        expected += L"builtin:1";
        expected.push_back(0);
        expected += (profile / L"fixture.png").native();
    }
    const bool matches = output.cbData == expected.size() * sizeof(wchar_t) &&
                         !std::memcmp(output.pbData, expected.data(), output.cbData);
    LocalFree(output.pbData);
    return matches;
}

void editSyntheticIcon(const PROCESS_INFORMATION& child, HWND panel, const std::filesystem::path& profile,
                       bool restart, const std::string& original)
{
    // The previous run may have moved the first built-in to the second slot.
    // From the bottom of the context menu, Up always lands on an icon command
    // for that pin, independent of the number of currently running windows.
    const auto iconCommand = [&] {
        require(PostMessageW(panel, WM_KEYDOWN, VK_HOME, 0) &&
                (!restart || !original.starts_with("2\n1\n") || PostMessageW(panel, WM_KEYDOWN, VK_RIGHT, 0)) &&
                PostMessageW(panel, WM_KEYDOWN, VK_APPS, 0), "queue built-in icon menu");
        HWND menu{};
        waitFor(child.hProcess, [&] {
            menu = visible(child.dwProcessId, L"VitraDockMenu");
            return readyMenu(menu, panel);
        }, "built-in icon menu did not open");
        send(menu, WM_KEYDOWN, VK_END, 0);
        send(menu, WM_KEYDOWN, VK_UP, 0);
        send(menu, WM_KEYDOWN, VK_RETURN, 0);
    };
    if (!restart) {
        for (UINT_PTR choice : {1u, 2u}) {
            const auto value = reinterpret_cast<HANDLE>(choice);
            require(SetPropW(panel, L"TestIconChoice", value) != FALSE, "set icon fixture decision");
            iconCommand();
            waitFor(child.hProcess, [&] { return GetPropW(panel, L"TestIconReviewed") == value; },
                    "single-icon preview not reviewed");
            if (choice == 1)
                require(!std::filesystem::exists(profile / L"Vitra" / L"icons.v1"), "cancel wrote icon data");
        }
        waitFor(child.hProcess, [&] { return iconSnapshot(profile, true); }, "PNG approval not saved");
    } else {
        require(iconSnapshot(profile, true), "wrong icon after restart");
        iconCommand(); // Restore inherited icon. No picker decision is available.
        waitFor(child.hProcess, [&] { return iconSnapshot(profile, false); }, "restore icon not saved");
        chooseSetting(child, panel, 14); // UndoIcon directly precedes UndoPins in live mode.
        waitFor(child.hProcess, [&] { return iconSnapshot(profile, true); }, "icon undo did not persist");
        require(!GetPropW(panel, L"TestIconReviewed"), "restore or undo opened a picker");
        std::puts("Synthetic Dock single icon: keyboard preview, cancel, apply, restart, restore and undo passed");
    }
    send(panel, WM_KEYDOWN, VK_ESCAPE, 0);
}

void editSyntheticPin(const PROCESS_INFORMATION& child, HWND panel, const std::filesystem::path& order,
                      bool restart, std::string& original)
{
    const std::string magic("VITRA2\0", 7);
    if (!restart) {
        // On an unusually narrow screen the drag exercise can be skipped.
        original = prefix(order);
        if (original.empty()) original = "1\n2\n3\n4\n5\n6\n";
    } else {
        require(prefix(order).starts_with(magic), "encrypted profile not retained on restart");
    }

    chooseSetting(child, panel, restart ? 6 : 5);
    if (!restart) {
        require(GetPropW(panel, L"TestPinConfirmed") == panel, "synthetic program not reviewed");
        waitFor(child.hProcess, [&] {
            const auto bytes = prefix(order);
            return bytes.size() > magic.size() && bytes.starts_with(magic);
        }, "adding a custom pin did not persist the protected profile");
    } else {
        // The last entry in the pin list is the custom app restored by Rust.
        const auto removeLast = [&] {
            HWND menu{};
            waitFor(child.hProcess, [&] {
                menu = visible(child.dwProcessId, L"VitraDockMenu");
                return readyMenu(menu, panel);
            }, "restored pin list did not appear");
            send(menu, WM_KEYDOWN, VK_END, 0);
            send(menu, WM_KEYDOWN, VK_RETURN, 0);
            waitFor(child.hProcess, [&] { return prefix(order) == original; },
                    "removing restored pin did not preserve the original order");
        };
        removeLast();
        // Use the same UndoPins action as Ctrl+Z without injecting global keys.
        // Live glass omits the optional retry row between Presentation and F2.
        constexpr int undoPins = 13;
        chooseSetting(child, panel, undoPins);
        waitFor(child.hProcess, [&] {
            const auto bytes = prefix(order);
            return bytes.size() > magic.size() && bytes.starts_with(magic);
        }, "undo did not restore the protected custom pin");
        chooseSetting(child, panel, 6);
        removeLast(); // Restored entry must also be present in the native menu.
        require(!GetPropW(panel, L"TestPinConfirmed"), "removal reopened the picker");
        require(reinterpret_cast<UINT_PTR>(GetPropW(panel, L"TestConsentRequests")) == 1u,
                "pin undo requested capture");
        std::puts("Synthetic Dock pin undo restored encrypted binding and native menu order");
    }
}

void exerciseAutoHide(const PROCESS_INFORMATION& child, HWND panel, HWND art, HWND surface,
                      const std::filesystem::path& profile)
{
    const auto mode = profile / L"Vitra" / L"dock-materials.json";
    require(!std::filesystem::exists(mode), "wrote visibility preference without an edit");
    require(IsWindowVisible(surface), "auto-hide must begin with live synthetic glass");
    constexpr int autoHide = 8;
    // Undoing only a visibility change must preserve an unsaved preset switch.
    // Wait for the host receipt too, since file replacement precedes it.
    const auto edge = reinterpret_cast<HANDLE>(UINT_PTR{1});
    require(SetPropW(panel, L"TestDockEdge", edge) != FALSE, "could not hold the Dock open");
    const auto frost = [&] {
        return reinterpret_cast<UINT_PTR>(GetPropW(panel, L"TestMaterialTransparency")) == 671u;
    };
    const auto savedMode = [&] {
        return reinterpret_cast<UINT_PTR>(GetPropW(panel, L"TestSavedVisibility"));
    };
    send(panel, WM_KEYDOWN, '2', 0);
    waitFor(child.hProcess, frost, "could not switch to frost before the shortcut");
    chooseSetting(child, panel, autoHide);
    waitFor(child.hProcess, [&] {
        return savedMode() == 2u && prefix(mode).find("\"visibility\": 1") != std::string::npos;
    }, "shortcut did not commit auto-hide");
    send(panel, WM_KEYDOWN, VK_F3, 0);
    waitFor(child.hProcess, [&] {
        return savedMode() == 1u && prefix(mode).find("\"visibility\": 0") != std::string::npos;
    }, "F3 did not restore floating mode");
    require(frost() && IsWindowVisible(surface), "shortcut undo changed the live preset");
    require(RemovePropW(panel, L"TestDockEdge") == edge, "could not release simulated pointer");
    std::puts("Synthetic Dock visibility undo preserved live frost");

    chooseSetting(child, panel, autoHide);
    send(panel, WM_KEYDOWN, VK_ESCAPE, 0); // Release keyboard navigation.
    waitFor(child.hProcess, [&] { return prefix(mode).find("\"visibility\": 1") != std::string::npos; },
            "auto-hide was not saved");
    waitFor(child.hProcess, [&] {
        DWORD affinity{};
        return !IsWindowVisible(panel) && !IsWindowVisible(art) && !IsWindowVisible(surface) &&
               !visible(child.dwProcessId, L"VitraDockMenu") &&
               (!GetWindowDisplayAffinity(panel, &affinity) || affinity == WDA_NONE);
    }, "idle Dock did not retract and retire the glass session");

    // Only the synthetic binary interprets this property. Keep the pointer
    // at the bottom edge until floating mode is committed.
    require(SetPropW(panel, L"TestDockEdge", edge) != FALSE, "could not simulate edge approach");
    waitFor(child.hProcess, [&] {
        BYTE alpha{};
        return IsWindowVisible(panel) && IsWindowVisible(art) &&
               !visible(child.dwProcessId, L"VitraDockSurface") &&
               GetLayeredWindowAttributes(panel, nullptr, &alpha, nullptr) && alpha == 255;
    }, "edge did not reveal the solid Dock");
    chooseSetting(child, panel, autoHide);
    waitFor(child.hProcess, [&] { return savedMode() == 1u && prefix(mode).find("\"visibility\": 0") != std::string::npos; },
            "floating mode was not saved");
    require(!std::filesystem::exists(profile / L"Vitra" / L"dock-visibility.txt"),
            "quick menu wrote a second visibility configuration");
    require(RemovePropW(panel, L"TestDockEdge") == edge, "could not release simulated pointer");
    require(reinterpret_cast<UINT_PTR>(GetPropW(panel, L"TestConsentRequests")) == 1u,
            "auto-hide or reveal requested capture without user intent");
    send(panel, WM_KEYDOWN, '1', 0);
    waitFor(child.hProcess, [&] {
        return IsWindowVisible(surface) && IsWindowVisible(art) &&
               reinterpret_cast<UINT_PTR>(GetPropW(panel, L"TestConsentRequests")) == 2u;
    }, "explicit authorization did not restore synthetic glass");
    excluded(panel);
    excluded(surface);
    excluded(art);
    std::puts("Synthetic Dock auto-hide, solid edge reveal and mode persistence passed");
}

void exercise(const PROCESS_INFORMATION& child, bool synthetic, const std::filesystem::path& profile,
              bool restart, std::string& original)
{
    const DWORD pid = child.dwProcessId;
    HWND panel{}, art{}, surface{};
    try {
        waitFor(child.hProcess, [&] {
            panel = visible(pid, L"VitraDockPanel");
            art = visible(pid, L"VitraDockArt");
            surface = visible(pid, L"VitraDockSurface");
            return panel && art && (!synthetic || surface);
        }, "missing Dock layers");
    } catch (...) {
        // Only this child's status. Do not log the catalog or any other HWND.
        wchar_t state[100]{};
        char utf8[400]{};
        if (panel) GetWindowTextW(panel, state, ARRAYSIZE(state));
        WideCharToMultiByte(CP_UTF8, 0, state, -1, utf8, sizeof(utf8), nullptr, nullptr);
        std::fprintf(stderr, "synthetic=%d panel=%d overlay=%d surface=%d prompts=%zu status=%s\n",
            int(synthetic), !!panel, !!art, !!surface, panel ?
            reinterpret_cast<size_t>(GetPropW(panel, L"TestConsentRequests")) : 0, utf8);
        throw;
    }
    // Let the UI thread finish positioning all layers before reading their bounds.
    send(panel, WM_NULL, 0, 0);

    MONITORINFO monitor{sizeof(MONITORINFO)};
    require(GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &monitor) != FALSE,
            "primary monitor unavailable");
    const auto work = monitor.rcWork;
    const auto bar = bounds(panel);
    const int dpi = GetDpiForWindow(panel);
    require(dpi > 0 && contains(work, bar) && work.bottom - bar.bottom <= MulDiv(60, dpi, 96) &&
            std::abs((bar.left + bar.right) - (work.left + work.right)) <= 2,
            "Dock not centered near bottom of primary work area");
    const auto overlay = bounds(art);
    require(contains(overlay, bar) && (GetWindowLongPtrW(art, GWL_EXSTYLE) & WS_EX_TRANSPARENT),
            "icon overlay misaligned or blocking input");
    if (synthetic) {
        require(contains(bounds(surface), bar), "glass surface misaligned");
        excluded(panel);
        excluded(surface);
        excluded(art);
    } else {
        require(!surface, "solid Dock showed glass");
    }

    // First application, independent of the number of running windows or visible slots.
    // Small work areas can scale the 80-DIP bar down below the monitor DPI.
    const int height = bar.bottom - bar.top;
    const int first = MulDiv(47, height, 80);
    const LPARAM point = MAKELPARAM(first, height / 2);
    // Queue the hover and context click behind the first scan. A direct
    // cross-process send could re-enter the shell enumeration from choose().
    require(PostMessageW(panel, WM_MOUSEMOVE, 0, point) &&
            PostMessageW(panel, WM_RBUTTONUP, 0, point), "could not queue application menu");
    HWND menu{};
    waitFor(child.hProcess, [&] {
        menu = visible(pid, L"VitraDockMenu");
        return readyMenu(menu, panel);
    }, "application menu did not appear");
    const auto popup = bounds(menu);
    const int anchor = bounds(panel).left + first;
    require(GetWindow(menu, GW_OWNER) == panel && contains(work, popup) &&
            popup.left <= anchor && anchor < popup.right && popup.bottom <= bar.top,
            "application menu not anchored above the first icon");
    if (synthetic) excluded(menu);
    send(menu, WM_KEYDOWN, VK_DOWN, 0);
    send(menu, WM_KEYDOWN, VK_ESCAPE, 0);
    waitFor(child.hProcess, [&] { return !visible(pid, L"VitraDockMenu"); }, "Escape left menu open");
    require(PostMessageW(panel, WM_KEYDOWN, VK_HOME, 0) &&
            PostMessageW(panel, WM_KEYDOWN, VK_APPS, 0), "could not queue keyboard menu");
    waitFor(child.hProcess, [&] { return visible(pid, L"VitraDockMenu") == menu && readyMenu(menu, panel); },
            "keyboard did not reopen application menu");
    send(menu, WM_KEYDOWN, VK_ESCAPE, 0);
    send(panel, WM_KEYDOWN, VK_ESCAPE, 0);
    require(!visible(pid, L"VitraDockMenu"), "keyboard menu did not close");
    waitFor(child.hProcess, [&] {
        // Check actual stacking after activating the input and closing its popup.
        // The solid background must never obscure the art.
        HWND cursor = GetWindow(panel, GW_HWNDPREV);
        for (int i = 0; cursor && i < 1024; ++i, cursor = GetWindow(cursor, GW_HWNDPREV))
            if (cursor == art) return true;
        return false;
    }, "input obscured Dock icons after menu dismissal");
    require(IsWindowVisible(panel) && IsWindowVisible(art) &&
            (visible(pid, L"VitraDockSurface") != nullptr) == synthetic, "menu changed presentation mode");
    require(reinterpret_cast<UINT_PTR>(GetPropW(panel, L"TestConsentRequests")) == (synthetic ? 1u : 0u),
            "unexpected synthetic consent count");

    // Verify the complete UI -> Rust edit -> atomic commit path in this
    // child's private profile. Never click a launcher as part of this test.
    if (synthetic) editSyntheticIcon(child, panel, profile, restart, original);
    const auto order = profile / L"Vitra" / L"dock-v1.txt";
    if (!restart && bar.right - bar.left >= MulDiv(216, height, 80)) {
        require(!std::filesystem::exists(order), "wrote settings without an edit");
        const LPARAM second = MAKELPARAM(MulDiv(109, height, 80), height / 2);
        // Queue normal input behind any outstanding layout. A synchronous
        // cross-process send can interrupt the previous activation or scan.
        require(PostMessageW(panel, WM_LBUTTONDOWN, MK_LBUTTON, point) != FALSE, "could not queue press");
        waitFor(child.hProcess, [&] { return hasCapture(panel); }, "drag did not acquire capture");
        // Force a delayed startup layout in the middle of a real drag.
        send(panel, vitra::dock::Bar::relayout, 0, 0);
        require(hasCapture(panel), "deferred layout cancelled drag capture");
        require(PostMessageW(panel, WM_MOUSEMOVE, MK_LBUTTON, second) &&
                PostMessageW(panel, WM_LBUTTONUP, 0, second), "could not queue drag and release");
        waitFor(child.hProcess, [&] { return !hasCapture(panel) && prefix(order).starts_with("2\n1\n"); },
                "drag did not reorder pins");
    }

    if (synthetic) {
        editSyntheticPin(child, panel, order, restart, original);
        if (restart) {
            // Exercise the real Dock blocker path without locking the machine.
            // The child uses a synthetic source and has no access to WGC.
            queueSettings(panel);
            waitFor(child.hProcess, [&] {
                return readyMenu(visible(pid, L"VitraDockMenu"), panel);
            }, "settings missing before simulated lock");
            send(panel, WM_WTSSESSION_CHANGE, WTS_SESSION_LOCK, 0);
            waitFor(child.hProcess, [&] {
                return !IsWindowVisible(panel) && !IsWindowVisible(art) && !IsWindowVisible(surface) &&
                       !visible(pid, L"VitraDockMenu");
            }, "lock did not hide every Dock layer");
            send(panel, WM_WTSSESSION_CHANGE, WTS_REMOTE_DISCONNECT, 0);
            send(panel, WM_WTSSESSION_CHANGE, WTS_REMOTE_CONNECT, 0);
            require(!IsWindowVisible(panel) && !IsWindowVisible(art), "connection incorrectly unlocked Dock");
            send(panel, WM_WTSSESSION_CHANGE, WTS_SESSION_UNLOCK, 0);
            waitFor(child.hProcess, [&] {
                BYTE alpha{};
                return IsWindowVisible(panel) && IsWindowVisible(art) && !IsWindowVisible(surface) &&
                       GetLayeredWindowAttributes(panel, nullptr, &alpha, nullptr) && alpha == 255;
            }, "unlock did not restore the solid Dock");
            require(reinterpret_cast<UINT_PTR>(GetPropW(panel, L"TestConsentRequests")) == 1u,
                    "unlock requested capture without user intent");
            std::puts("Synthetic Dock lock, menu dismissal and solid recovery passed");
        } else {
            exerciseAutoHide(child, panel, art, surface, profile);
        }
        send(panel, WM_KEYDOWN, '3', 0);
        waitFor(child.hProcess, [&] {
            DWORD affinity{};
            BYTE alpha{};
            return !visible(pid, L"VitraDockSurface") && IsWindowVisible(art) &&
                   IsWindowVisible(panel) && GetLayeredWindowAttributes(panel, nullptr, &alpha, nullptr) &&
                   alpha == 255 && (!GetWindowDisplayAffinity(panel, &affinity) || affinity == WDA_NONE);
        }, "pause did not retire glass and restore solid Dock");
        require(reinterpret_cast<UINT_PTR>(GetPropW(panel, L"TestConsentRequests")) == (restart ? 1u : 2u),
                "pausing prompted for consent again");
    }

    require(PostMessageW(panel, WM_CLOSE, 0, 0) != FALSE, "WM_CLOSE failed");
    DWORD code{};
    require(WaitForSingleObject(child.hProcess, 5000) == WAIT_OBJECT_0 &&
            GetExitCodeProcess(child.hProcess, &code) && code == 0, "unclean Dock exit");
}

void instance(const wchar_t* path, bool synthetic, const std::filesystem::path& profile,
              bool restart, std::string& original)
{
    std::wstring command = L"\"" + std::wstring(path) + L"\"";
    if (!synthetic) command += L" --solid";
    STARTUPINFOW startup{sizeof(STARTUPINFOW)};
    PROCESS_INFORMATION child{};
    require(CreateProcessW(path, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                           &startup, &child) != FALSE, "Dock startup failed");
    CloseHandle(child.hThread);
    try {
        exercise(child, synthetic, profile, restart, original);
    } catch (...) {
        if (WaitForSingleObject(child.hProcess, 0) == WAIT_TIMEOUT) {
            TerminateProcess(child.hProcess, 1);
            WaitForSingleObject(child.hProcess, 2000);
        }
        CloseHandle(child.hProcess);
        throw;
    }
    CloseHandle(child.hProcess);
}

void run(const wchar_t* path, bool synthetic)
{
    namespace fs = std::filesystem;
    const auto file = fs::path(path).filename();
    require(lstrcmpiW(file.c_str(), synthetic ? L"VitraDockSynthetic.exe" : L"VitraDock.exe") == 0,
            "unexpected Dock binary");
    // Process-local override inherited only by the test child. Never read a user's pins.
    const auto profile = fs::current_path() / (L"dock-test-" + std::to_wstring(GetCurrentProcessId()) +
        L"-" + std::to_wstring(GetTickCount64()) + (synthetic ? L"-synthetic" : L"-solid"));
    require(fs::create_directory(profile) && SetEnvironmentVariableW(L"LOCALAPPDATA", profile.c_str()),
            "could not isolate Dock settings");
    if (synthetic) {
        makeIcon(profile / L"fixture.png");
        require(SetEnvironmentVariableW(L"VITRA_TEST_ICON_FIXTURE", L"1") != FALSE, "opt into icon fixture");
    }
    std::string original;
    instance(path, synthetic, profile, false, original);
    if (synthetic) {
        instance(path, true, profile, true, original);
        std::puts("Synthetic Dock pin, protected profile, restart, unpin and order recovery passed");
    }
    const auto settings = profile / L"Vitra";
    DeleteFileW((profile / L"fixture.png").c_str());
    DeleteFileW((settings / L"icons.v1").c_str());
    DeleteFileW((settings / L"icons.v1.lock").c_str());
    DeleteFileW((settings / L"display-links.v1.lock").c_str());
    DeleteFileW((settings / L"dock-v1.txt").c_str());
    DeleteFileW((settings / L"dock-v1.bak").c_str());
    DeleteFileW((settings / L"dock-v1.txt.lock").c_str());
    DeleteFileW((settings / L"dock-visibility.txt").c_str());
    DeleteFileW((settings / L"dock-materials.json").c_str());
    DeleteFileW((settings / L"dock-materials.json.bak").c_str());
    DeleteFileW((settings / L"dock-materials.json.lock").c_str());
    RemoveDirectoryW(settings.c_str());
    RemoveDirectoryW(profile.c_str());
}

} // namespace

int wmain(int argc, wchar_t** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc != 3) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try {
        run(argv[1], false);
        std::puts("Solid Dock placement, hover input, menu and shutdown passed");
        run(argv[2], true);
        std::puts("Synthetic Dock glass, overlay, menu and shutdown passed");
        return 0;
    } catch (const std::filesystem::filesystem_error&) {
        std::fputs("Dock window: could not prepare test profile\n", stderr);
        return 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Dock window: %s\n", e.what());
        return 1;
    }
}
