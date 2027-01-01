// Inspect our own windows only. Pinning uses a synthetic picker. Repair uses
// the owned default-No review dialog. Grid actions never launch a tile.
#include <windows.h>
#include <wtsapi32.h>
#include "bar.h"
#include "desktop_prompt.h"
#include "dock_pin_fixture.h"
#include "e13/i/profile_cleanup.h"
#include "e13/s/programs_fixture.h"
#include "visuals.h"
#include <wincrypt.h>
#include <dpapi.h>

#pragma comment(lib, "crypt32.lib")

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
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
    char bytes[8192]{};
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

void searchSettings(const PROCESS_INFORMATION& child, HWND panel, bool dockPage)
{
    using Editor = vitra::MaterialEditor;
    constexpr auto requested = vitra::dock::Launcher::settingsRequested;
    const auto pid = child.dwProcessId;
    send(panel, requested, 0, 0);
    require(!visible(pid, Editor::className), "empty settings message opened the editor");

    // Live primary Dock, before any icon edit. Optional paging rows are
    // above Search. No application result receives an activation message.
    chooseSetting(child, panel, 19);
    HWND launcher{};
    waitFor(child.hProcess, [&] {
        launcher = visible(pid, L"VitraDockLauncher");
        return launcher && GetWindow(launcher, GW_OWNER) == panel && IsWindowVisible(GetDlgItem(launcher, 103));
    }, "search launcher did not open");
    send(GetDlgItem(launcher, 103), BM_CLICK, 0, 0);
    wchar_t text[64]{};
    GetWindowTextW(launcher, text, ARRAYSIZE(text));
    require(std::wstring_view(text) == L"琉境 · 设置", "settings scope not selected");
    const auto query = GetDlgItem(launcher, 101);
    send(query, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(dockPage ? L"Dock" : L"材质"));
    const auto tile = GetDlgItem(launcher, 110);
    send(tile, WM_GETTEXT, ARRAYSIZE(text), reinterpret_cast<LPARAM>(text));
    require(IsWindowVisible(tile) && !IsWindowVisible(GetDlgItem(launcher, 111)) &&
            std::wstring_view(text) == (dockPage ? L"琉境 · Dock 设置" : L"琉境 · 材质设置"),
            "settings result is not unique");
    require(PostMessageW(query, WM_KEYDOWN, VK_RETURN, 0) != FALSE, "queue settings result");
    HWND editor{};
    waitFor(child.hProcess, [&] {
        editor = visible(pid, Editor::className);
        return !IsWindowVisible(launcher) && editor && GetWindow(editor, GW_OWNER) == panel &&
               IsWindowVisible(GetDlgItem(editor, dockPage ? Editor::IconSize : Editor::Transparency)) &&
               !IsWindowVisible(GetDlgItem(editor, dockPage ? Editor::Transparency : Editor::IconSize));
    }, "settings request opened the wrong page");
    excluded(editor);
    require(PostMessageW(editor, WM_KEYDOWN, VK_ESCAPE, 0) != FALSE, "queue editor cancellation");
    waitFor(child.hProcess, [&] { return !IsWindow(editor); }, "editor was not dismissed");
    send(panel, requested, 0, 0);
    require(!visible(pid, Editor::className) && visible(pid, L"VitraDockSurface") &&
            reinterpret_cast<UINT_PTR>(GetPropW(panel, L"TestConsentRequests")) == 1u,
            "settings replay opened the editor or changed consent");
    std::puts(dockPage ? "Search opened Dock settings" : "Search opened material settings");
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

// The first VG_SYNC for --solid pauses the host and cancels transient
// actions. Visible layers and a synchronous WM_NULL can both precede it.
bool initialSolidReady(HWND panel)
{
    wchar_t title[128]{};
    return panel && GetWindowTextW(panel, title, ARRAYSIZE(title)) &&
           std::wstring_view(title).ends_with(L"纯色 · 已停止采集");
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
            return panel && art && (synthetic ? surface != nullptr : initialSolidReady(panel));
        }, "initial Dock layers or startup command did not settle");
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
    if (synthetic) {
        searchSettings(child, panel, restart);
        editSyntheticIcon(child, panel, profile, restart, original);
    }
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

template<class Exercise>
void withInstance(const wchar_t* path, bool solid, Exercise test, bool normalShow = false)
{
    std::wstring command = L"\"" + std::wstring(path) + L"\"";
    if (solid) command += L" --solid";
    STARTUPINFOW startup{sizeof(STARTUPINFOW)};
    if (normalShow) {
        // The runner may hide a GUI process's first ShowWindow. The Dock
        // layers use SetWindowPos, so the first show can be the modal.
        startup.dwFlags = STARTF_USESHOWWINDOW;
        startup.wShowWindow = SW_SHOWNORMAL;
    }
    PROCESS_INFORMATION child{};
    require(CreateProcessW(path, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                           &startup, &child) != FALSE, "Dock startup failed");
    CloseHandle(child.hThread);
    try {
        test(child);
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

HWND solidPanel(const PROCESS_INFORMATION& child)
{
    HWND panel{};
    waitFor(child.hProcess, [&] {
        panel = visible(child.dwProcessId, L"VitraDockPanel");
        return initialSolidReady(panel) && visible(child.dwProcessId, L"VitraDockArt");
    }, "initial solid command did not settle");
    return panel;
}

#include "e13/i/grid.h"

// Read only the static text of our child's own, default-No repair dialog.
// Never find a confirmation by title alone or send desktop-wide keystrokes.
HWND reviewDialog(const PROCESS_INFORMATION& child, HWND panel, bool second,
                  const std::wstring& oldField, const std::wstring& newField)
{
    RemovePropW(panel, L"TestBindingStep");
    require(PostMessageW(panel, WM_KEYDOWN, VK_HOME, 0) &&
            (!second || PostMessageW(panel, WM_KEYDOWN, VK_RIGHT, 0)) &&
            PostMessageW(panel, WM_KEYDOWN, VK_APPS, 0), "repair context menu");
    HWND menu{};
    waitFor(child.hProcess, [&] {
        menu = visible(child.dwProcessId, L"VitraDockMenu");
        return readyMenu(menu, panel);
    }, "repair menu never took capture");
    // Custom pins without an icon override end with Repair, Icon, Unpin.
    for (auto key : {VK_END, VK_UP, VK_UP, VK_RETURN})
        require(PostMessageW(menu, WM_KEYDOWN, key, 0) != FALSE, "queue repair choice");
    HWND dialog{};
    unsigned stage{};
    const auto shown = [&] {
        // This fixture owns the COM apartment that created the shortcut.
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        // Other owned windows (notably the icon layer) may precede the
        // modal in Z order. Check every candidate on the panel's UI thread.
        struct Search { HWND owner, found; unsigned& seen; } search{panel, nullptr, stage};
        EnumThreadWindows(GetWindowThreadProcessId(panel, nullptr), [](HWND window, LPARAM data) -> BOOL {
            auto& s = *reinterpret_cast<Search*>(data);
            wchar_t type[64]{};
            GetClassNameW(window, type, ARRAYSIZE(type));
            if (std::wstring_view(type) != L"#32770" && GetClassLongPtrW(window, GCW_ATOM) != 32770) return TRUE;
            s.seen |= 1;
            if (GetWindow(window, GW_OWNER) != s.owner) return TRUE;
            s.seen |= 2;
            wchar_t title[128]{};
            GetWindowTextW(window, title, ARRAYSIZE(title));
            if (std::wstring_view(title) != L"琉境 · 修复启动绑定") return TRUE;
            s.seen |= 4;
            if (!GetDlgItem(window, IDYES) || !GetDlgItem(window, IDNO)) return TRUE;
            s.seen |= 8;
            s.found = window;
            return FALSE;
        }, reinterpret_cast<LPARAM>(&search));
        dialog = search.found;
        DWORD pid{};
        if (!dialog || !GetWindowThreadProcessId(dialog, &pid) || pid != child.dwProcessId) return false;
        return IsWindowVisible(dialog) != FALSE;
    };
    try { waitFor(child.hProcess, shown, "missing repair review"); }
    catch (...) {
        std::fprintf(stderr, "Dock repair: step=%zu popup=%u second=%d\n",
                     size_t(GetPropW(panel, L"TestBindingStep")), stage, int(second));
        EnumThreadWindows(GetWindowThreadProcessId(panel, nullptr), [](HWND window, LPARAM data) -> BOOL {
            if (IsWindowVisible(window) || GetClassLongPtrW(window, GCW_ATOM) == 32770)
                std::fprintf(stderr, "Fixture window: atom=%u owner=%d enabled=%d yes=%d no=%d\n",
                    unsigned(GetClassLongPtrW(window, GCW_ATOM)),
                    int(GetWindow(window, GW_OWNER) == reinterpret_cast<HWND>(data)),
                    int(IsWindowEnabled(window)), int(GetDlgItem(window, IDYES) != nullptr),
                    int(GetDlgItem(window, IDNO) != nullptr));
            return TRUE;
        }, reinterpret_cast<LPARAM>(panel));
        throw;
    }
    DWORD_PTR button{};
    require(SendMessageTimeoutW(dialog, DM_GETDEFID, 0, 0, SMTO_ABORTIFHUNG, 2000, &button) &&
            HIWORD(button) == DC_HASDEFID && LOWORD(button) == IDNO, "unsafe repair default");
    HWND label{};
    while ((label = FindWindowExW(dialog, label, L"Static", nullptr))) {
        wchar_t text[4096]{};
        DWORD_PTR length{};
        if (!SendMessageTimeoutW(label, WM_GETTEXT, ARRAYSIZE(text), reinterpret_cast<LPARAM>(text),
                                 SMTO_ABORTIFHUNG, 2000, &length) || !length) continue;
        const std::wstring_view review(text);
        const auto split = review.find(L"新绑定（");
        if (split != review.npos && review.substr(0, split).find(oldField) != review.npos &&
            review.substr(split).find(newField) != review.npos) return dialog;
    }
    throw std::runtime_error("repair did not show old and new launch fields");
}

void repairScenario(const wchar_t* executable)
{
    namespace fs = std::filesystem;
    using Fixture = dock_fixture::PrivatePrograms;
    using vitra::BindingOutcome;
    using vitra::dock::Launch;
    require(fs::path(executable).filename() == L"VitraDockSynthetic.exe", "expected synthetic Dock");
    require(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "fixture COM");
    struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
    const auto tag = L"VitraRepair-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                     std::to_wstring(GetTickCount64());
    const auto sandbox = fs::canonical(fs::current_path());
    const auto root = sandbox / tag;
    const auto dir = root / L"Vitra";
    const auto programs = root / L"Programs";
    const auto profile = dir / L"dock-v1.txt";
    require(fs::create_directory(root) && fs::create_directory(dir) &&
            SetEnvironmentVariableW(L"LOCALAPPDATA", root.c_str()) &&
            SetEnvironmentVariableW(L"VITRA_TEST_PROGRAMS", programs.c_str()), "isolate repair directory");
    const auto signal = L"Local\\" + tag;
    struct Guard {
        HANDLE value;
        ~Guard() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    } guard{CreateEventW(nullptr, TRUE, FALSE, signal.c_str())};
    const auto lockProfile = [&] {
        const auto lock = CreateFileW((dir / L"dock-v1.txt.lock").c_str(), GENERIC_READ, 0, nullptr,
                                      OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        require(lock != INVALID_HANDLE_VALUE, "hold profile lock");
        return Guard{lock};
    };
    require(guard.value && GetLastError() != ERROR_ALREADY_EXISTS &&
            SetEnvironmentVariableW(L"VITRA_TEST_REPAIR_EVENT", signal.c_str()), "repair sentinel");
    wchar_t self[1024]{};
    const auto n = GetModuleFileNameW(nullptr, self, ARRAYSIZE(self));
    require(n && n < ARRAYSIZE(self), "controller path");
    const auto target = root / L"LinkTarget.exe";
    const auto old = root / L"app-1.9" / L"Editor.exe";
    const auto next = root / L"app-1.10" / L"Editor.exe";
    require(fs::create_directory(old.parent_path()) && fs::create_directory(next.parent_path()) &&
            fs::copy_file(self, target) && fs::copy_file(self, old) && fs::copy_file(self, next),
            "prepare private executable fixtures");
    const Fixture fixture(programs, target);
    const auto& link = fixture.original;
    const auto& moved = fixture.candidate;
    const auto writeLink = [&](const wchar_t* args) {
        dock_fixture::shortcut(link, root, target.native(), args);
    };
    const auto writeCandidate = [&](const wchar_t* args) {
        dock_fixture::shortcut(moved, root, target.native(), args);
    };
    const auto resolved = [](const fs::path& path) {
        auto app = vitra::dock::resolveLaunch(path.native());
        require(app.has_value(), "resolve private fixture");
        return *app;
    };
    const auto record = [](const Launch& shortcut, const Launch& editor) {
        const auto encode = [](std::string& body, const Launch& app) {
            for (const auto* field : {&app.label, &app.source, &app.target, &app.args, &app.workdir, &app.model}) {
                const auto utf8 = fs::path(*field).u8string();
                body.append(reinterpret_cast<const char*>(utf8.data()), utf8.size());
                body.push_back('\0');
            }
        };
        std::string body("16\0", 3);
        encode(body, shortcut);
        body.append("17\0", 3);
        encode(body, editor);
        body.append("4\0", 2);
        return body;
    };
    const auto initial = resolved(link), prior = resolved(old), upgraded = resolved(next);
    const auto original = record(initial, prior);
    const auto cipher = dock_fixture::profileData(original);
    {
        std::ofstream file(profile, std::ios::binary);
        file.write(cipher.data(), std::streamsize(cipher.size()));
        file.close();
        require(file.good(), "seed encrypted pins");
    }
    writeLink(L"--profile=work");
    const auto revised = resolved(link);
    auto recovered = revised;
    recovered.source = moved.native();
    require(fs::remove(old), "simulate application upgrade");
    const auto stored = [&] { return dock_fixture::profileData(prefix(profile), false); };

    for (const bool restart : {false, true}) {
        withInstance(executable, true, [&](const PROCESS_INFORMATION& child) {
            const auto panel = solidPanel(child);
            waitFor(child.hProcess, [&] { return GetPropW(panel, L"TestCyclePin") != nullptr; },
                    "repair profile not loaded");
            require(SetPropW(panel, L"TestBindingTrace", panel) != FALSE, "enable binding observer");
            const auto waitOutcome = [&](BindingOutcome expected) {
                waitFor(child.hProcess, [&] { return GetPropW(panel, L"TestBindingOutcome") != nullptr; },
                        "repair action did not settle");
                require(reinterpret_cast<UINT_PTR>(RemovePropW(panel, L"TestBindingOutcome")) == UINT_PTR(expected),
                        "unexpected repair outcome");
                std::printf("Dock repair: outcome %u\n", unsigned(expected));
                require(WaitForSingleObject(guard.value, 0) == WAIT_TIMEOUT, "repair started an executable");
            };
            const auto answer = [&](HWND prompt, int button, BindingOutcome expected) {
                require(PostMessageW(GetDlgItem(prompt, button), BM_CLICK, 0, 0) != FALSE, "review answer");
                waitOutcome(expected);
            };
            const auto review = [&] {
                return reviewDialog(child, panel, false, L"--profile=Work", L"--profile=work");
            };
            if (!restart) {
                answer(review(), IDNO, BindingOutcome::Cancelled);
                require(prefix(profile) == cipher, "cancellation rewrote the profile");
                auto prompt = review();
                writeLink(L"--profile=Changed");
                answer(prompt, IDYES, BindingOutcome::Stale);
                require(prefix(profile) == cipher, "late target change was committed");
                writeLink(L"--profile=work");
                {
                    const auto lock = lockProfile();
                    answer(review(), IDYES, BindingOutcome::Failed);
                    require(prefix(profile) == cipher, "failed repair modified old file");
                }
                answer(review(), IDYES, BindingOutcome::Saved);
                require(stored() == record(revised, prior), "case-only args or pin order lost");
                // Queue the keys behind the binding publication and relayout.
                // As with the repair action, do not interleave cross-thread
                // synchronous sends with an active SetWindowPos or menu show.
                RemovePropW(panel, L"TestBindingStep");
                queueSettings(panel);
                HWND menu{};
                waitFor(child.hProcess, [&] {
                    menu = visible(child.dwProcessId, L"VitraDockMenu");
                    return readyMenu(menu, panel);
                }, "missing settings menu for binding undo");
                require(PostMessageW(menu, WM_KEYDOWN, VK_END, 0) != FALSE, "queue End");
                for (int i = 0; i < 14; ++i)
                    require(PostMessageW(menu, WM_KEYDOWN, VK_UP, 0) != FALSE, "queue undo row");
                require(PostMessageW(menu, WM_KEYDOWN, VK_RETURN, 0) != FALSE, "queue undo");
                waitFor(child.hProcess, [&] { return GetPropW(panel, L"TestBindingStep") != nullptr; },
                        "undo menu did not dispatch");
                const auto command = UINT_PTR(GetPropW(panel, L"TestBindingStep"));
                std::printf("Dock repair: undo dispatch %zu\n", size_t(command));
                require(command == UINT_PTR(BindingOutcome::Undo), "binding undo not selected or busy");
                waitOutcome(BindingOutcome::Saved);
                require(stored() == original, "binding undo changed another pin");
                answer(review(), IDYES, BindingOutcome::Saved);
                answer(reviewDialog(child, panel, true, old.native(), next.native()), IDYES, BindingOutcome::Saved);
                require(stored() == record(revised, upgraded), "numeric upgrade or order changed");
                std::puts("Dock repair: actual menu, cancel, late change, busy writer, retry, undo and upgrade passed");

                // Only the source changes. Every attempt must rediscover the
                // same unique Programs link, including after a failed save.
                fixture.moveOriginal();
                require(record(resolved(moved), upgraded) == record(recovered, upgraded),
                        "moving the shortcut changed more than its source");
                const auto baseline = prefix(profile);
                const auto missing = [&] {
                    return reviewDialog(child, panel, false, L"来源　" + link.native(), L"来源　" + moved.native());
                };
                const auto reject = [&](HWND reviewWindow, BindingOutcome outcome) {
                    answer(reviewWindow, IDYES, outcome);
                    require(prefix(profile) == baseline, "stale or failed recovery changed encrypted pins");
                };
                // dock.index checks each new report. Here the same changes
                // must all invalidate the user's earlier menu confirmation.
                for (const auto& expected : Fixture::rechecks) {
                    prompt = missing();
                    fixture.changeBeforeConfirmation(expected.change, initial.args);
                    reject(prompt, BindingOutcome::Stale);
                    switch (expected.change) {
                    case Fixture::Change::ReturnOriginal:
                        require(fs::remove(link), "remove restored shortcut");
                        break;
                    case Fixture::Change::AddSecond:
                        require(fs::remove(fixture.second), "remove duplicate candidate");
                        break;
                    case Fixture::Change::ChangeArguments:
                        writeCandidate(revised.args.c_str());
                        break;
                    }
                }
                // A second source can also match by EXE stem, not link label.
                const auto other = fixture.second.parent_path() / (target.stem().native() + L".lnk");
                prompt = missing();
                fixture.changeBeforeConfirmation(Fixture::Change::AddSecond);
                fs::rename(fixture.second, other);
                reject(prompt, BindingOutcome::Stale);
                require(fs::remove(other), "remove stem-matched candidate");
                {
                    const auto lock = lockProfile();
                    reject(missing(), BindingOutcome::Failed);
                }
                answer(missing(), IDYES, BindingOutcome::Saved);
                require(stored() == record(recovered, upgraded), "missing link recovery changed another pin or order");
                std::puts("Dock repair: original returned, duplicate, changed args, blocked write and retry passed");
            } else {
                require(stored() == record(recovered, upgraded), "repair did not survive restart");
                writeCandidate(L"--profile=AfterRestart");
                answer(reviewDialog(child, panel, false, L"--profile=work", L"--profile=AfterRestart"),
                       IDNO, BindingOutcome::Cancelled);
                require(stored() == record(recovered, upgraded), "reloaded binding replaced on cancel");
            }
            require(!GetPropW(panel, L"TestConsentRequests"), "binding change requested capture");
            require(PostMessageW(panel, WM_CLOSE, 0, 0) != FALSE, "close repair fixture");
            DWORD status{};
            require(WaitForSingleObject(child.hProcess, 5000) == WAIT_OBJECT_0 &&
                    GetExitCodeProcess(child.hProcess, &status) && !status, "repair child failed to exit");
        }, true);
    }
    require(WaitForSingleObject(guard.value, 0) == WAIT_TIMEOUT, "repair launched a test target");
    std::puts("Dock repair: restart readback, pin order, no launch and no capture passed");
    // Both synthetic processes have exited. Include all their profile locks
    // and backups, but never follow a redirected fixture root.
    require(dock_fixture::clearProfile(root, tag), "repair fixture cleanup failed");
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
    withInstance(path, !synthetic, [&](const auto& child) { exercise(child, synthetic, profile, false, original); });
    if (synthetic) {
        withInstance(path, false, [&](const auto& child) { exercise(child, true, profile, true, original); });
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
    // Both fixture executables are copies of this controller. An accidental
    // launch signals the parent, then exits before any other action.
    wchar_t event[128]{};
    const auto count = GetEnvironmentVariableW(L"VITRA_TEST_REPAIR_EVENT", event, ARRAYSIZE(event));
    if (count && count < ARRAYSIZE(event) && std::wstring_view(event).starts_with(L"Local\\VitraRepair-")) {
        if (HANDLE trigger = OpenEventW(EVENT_MODIFY_STATE, FALSE, event)) {
            SetEvent(trigger);
            CloseHandle(trigger);
        }
        return 3;
    }
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc != 3) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try {
        if (std::wstring_view(argv[1]) == L"--grid") {
            gridScenario(argv[2]);
            return 0;
        }
        if (std::wstring_view(argv[1]) == L"--repair") {
            repairScenario(argv[2]);
            return 0;
        }
        run(argv[1], false);
        std::puts("Solid Dock placement, hover input, menu and shutdown passed");
        run(argv[2], true);
        std::puts("Synthetic Dock glass, overlay, menu and shutdown passed");
        return 0;
    } catch (const std::filesystem::filesystem_error& e) {
        std::fprintf(stderr, "Dock window: private filesystem operation failed (%d)\n", e.code().value());
        return 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Dock window: %s\n", e.what());
        return 1;
    }
}
