// Drive only the two link-time synthetic hosts. Never sample the desktop or
// automate system dialogs. All settings live under a fresh test profile.
#include "material_editor.h"
#include <commctrl.h>
#include <wtsapi32.h>

#include <algorithm>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using Editor = vitra::MaterialEditor;

void require(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

void post(HWND window, UINT msg, WPARAM w, LPARAM l = 0)
{
    require(window && PostMessageW(window, msg, w, l), "could not queue input");
}

DWORD_PTR send(HWND window, UINT msg, WPARAM w = 0, LPARAM l = 0)
{
    DWORD_PTR result{};
    require(window && SendMessageTimeoutW(window, msg, w, l, SMTO_ABORTIFHUNG | SMTO_BLOCK, 2500, &result),
            "editor message timed out");
    return result;
}

void slide(HWND editor, int id, int value)
{
    auto slider = GetDlgItem(editor, id);
    require(IsWindowVisible(slider) && IsWindowEnabled(slider), "slider unavailable");
    send(slider, TBM_SETPOS, TRUE, value);
    send(editor, WM_HSCROLL, MAKEWPARAM(TB_THUMBTRACK, value), reinterpret_cast<LPARAM>(slider));
}

void savePreview(const fs::path& bmp, const fs::path& output)
{
    require(fs::is_regular_file(bmp) && fs::file_size(bmp) > 1000, "settings client print empty");
    fs::copy_file(bmp, output, fs::copy_options::overwrite_existing);
    fs::remove(bmp);
}

// Allow atomic replacement by the controller while polling for a commit.
std::string readProfile(const fs::path& path)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    char bytes[16 * 1024 + 1]; // Serde store's file size limit plus an overflow byte.
    DWORD count{};
    const bool ok = ReadFile(file, bytes, sizeof(bytes), &count, nullptr) && count < sizeof(bytes);
    CloseHandle(file);
    return ok ? std::string(bytes, count) : std::string{};
}

struct Host {
    PROCESS_INFORMATION child{};
    HWND panel{};
    const wchar_t* panelClass;
    const wchar_t* surface;

    Host(const wchar_t* path, bool dock, bool safe = false) : panelClass(dock ? L"VitraDockPanel" : L"VitraDesktopPanel"),
                                         surface(dock ? L"VitraDockSurface" : L"VitraDesktopSurface")
    {
        require(lstrcmpiW(fs::path(path).filename().c_str(),
                          dock ? L"VitraDockSynthetic.exe" : L"VitraGlassSynthetic.exe") == 0,
                "expected a synthetic host");
        std::wstring command = L"\"" + std::wstring(path) + L"\"";
        if (safe) command += L" --safe-mode";
        STARTUPINFOW startup{sizeof(STARTUPINFOW)};
        require(CreateProcessW(path, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                               &startup, &child) != FALSE, "synthetic startup failed");
        CloseHandle(child.hThread);
    }

    ~Host()
    {
        if (WaitForSingleObject(child.hProcess, 0) == WAIT_TIMEOUT) {
            TerminateProcess(child.hProcess, 1);
            WaitForSingleObject(child.hProcess, 2000);
        }
        CloseHandle(child.hProcess);
    }

    template<class Predicate>
    void wait(Predicate ready, const char* message) const
    {
        const auto deadline = GetTickCount64() + 6000;
        while (!ready()) {
            require(GetTickCount64() < deadline, message);
            require(WaitForSingleObject(child.hProcess, 15) == WAIT_TIMEOUT, "synthetic host exited early");
        }
    }

    HWND visible(const wchar_t* type) const
    {
        HWND window{};
        while ((window = FindWindowExW(nullptr, window, type, nullptr))) {
            DWORD pid{};
            GetWindowThreadProcessId(window, &pid);
            if (pid == child.dwProcessId && IsWindowVisible(window)) return window;
        }
        return nullptr;
    }

    bool showing(UINT_PTR transparency) const
    {
        return reinterpret_cast<UINT_PTR>(GetPropW(panel, L"TestMaterialTransparency")) == transparency + 1 &&
               visible(surface);
    }

    void start(UINT_PTR expected)
    {
        wait([&] {
            panel = visible(panelClass);
            return panel && showing(expected);
        }, "wrong initial material or missing synthetic surface");
        require(reinterpret_cast<UINT_PTR>(GetPropW(panel, L"TestConsentRequests")) == 1,
                "startup did not ask for fresh consent");
    }

    HWND open(UINT_PTR expected, bool solid = false) const
    {
        HWND editor{};
        ULONGLONG nextAttempt{};
        wait([&] {
            editor = visible(Editor::className);
            // A previous cancel can leave a restore acknowledgement pending.
            // Allow the host to finish that transaction before reopening.
            if (!editor && GetTickCount64() >= nextAttempt) {
                post(panel, WM_KEYDOWN, VK_F2);
                nextAttempt = GetTickCount64() + 250;
            }
            return editor && GetWindow(editor, GW_OWNER) == panel && IsWindowVisible(GetDlgItem(editor, Editor::Apply));
        }, "missing owned editor");
        if (solid) {
            require(!IsWindowEnabled(GetDlgItem(editor, Editor::MaterialPage)), "solid mode enabled optics");
            send(GetDlgItem(editor, Editor::MaterialPage), BM_CLICK);
            require(IsWindowVisible(GetDlgItem(editor, Editor::IconSize)) &&
                    !IsWindowVisible(GetDlgItem(editor, Editor::Transparency)), "solid mode opened optics");
            return editor;
        }
        DWORD affinity{};
        require(GetWindowDisplayAffinity(editor, &affinity) && affinity == WDA_EXCLUDEFROMCAPTURE,
                "editor not excluded from capture");
        for (int id = Editor::Transparency; id <= Editor::Radius; ++id)
            require(IsWindowVisible(GetDlgItem(editor, id)) != FALSE, "missing material slider");
        require(send(GetDlgItem(editor, Editor::Transparency), TBM_GETPOS) == expected,
                "slider disagrees with applied material");
        return editor;
    }

    void preview(HWND editor, int value) const
    {
        slide(editor, Editor::Transparency, value);
        wait([&] { return showing(value); }, "slider did not preview on the live panel");
    }

    bool layout(bool customized) const
    {
        // Verify actual placement in addition to the presented icon size. The
        // inventory can vary across restarts, so infer the number of slots.
        const int size = customized ? 50 : 44, pitch = size + (customized ? 20 : 18);
        RECT rect{};
        MONITORINFO info{sizeof(info)};
        const int dpi = int(GetDpiForWindow(panel));
        if (reinterpret_cast<UINT_PTR>(GetPropW(panel, L"TestTheme")) != UINT_PTR(customized ? 2 : 1))
            return false;
        if (reinterpret_cast<UINT_PTR>(GetPropW(panel, L"TestDockIconSize")) != UINT_PTR(size + 1) ||
            !dpi || !GetWindowRect(panel, &rect) ||
            !GetMonitorInfoW(MonitorFromWindow(panel, MONITOR_DEFAULTTONEAREST), &info)) return false;
        const auto px = [dpi](int dip) { return MulDiv(dip, dpi, 96); };
        const int width = rect.right - rect.left;
        const int count = (MulDiv(width, 96, dpi) - 92 + pitch / 2) / pitch;
        const auto work = info.rcWork;
        return count > 0 && std::abs(width - px(92 + count * pitch)) <= 1 &&
               std::abs(work.bottom - rect.bottom - px(customized ? 20 : 12)) <= 1 &&
               (customized ? std::abs(work.right - rect.right - px(12)) <= 1 :
                             std::abs(rect.left + rect.right - work.left - work.right) <= 2);
    }

    void customize(HWND editor, bool print) const
    {
        send(GetDlgItem(editor, Editor::DockPage), BM_CLICK);
        if (print) {
            send(GetDlgItem(editor, Editor::ThemeSystem), BM_CLICK);
            wait([&] { return reinterpret_cast<UINT_PTR>(GetPropW(panel, L"TestTheme")) == 3; },
                 "system theme did not preview");
        }
        send(GetDlgItem(editor, Editor::ThemeDark), BM_CLICK);
        send(GetDlgItem(editor, Editor::AlignRight), BM_CLICK);
        slide(editor, Editor::Spacing, 20);
        slide(editor, Editor::Margin, 20);
        slide(editor, Editor::Intensity, 68);
        if (print) {
            send(GetDlgItem(editor, Editor::AutoHide), BM_CLICK);
            require(SetPropW(panel, L"TestPrintDockSettings", reinterpret_cast<HANDLE>(UINT_PTR(50 + 1))),
                    "could not request Dock settings print");
        }
        slide(editor, Editor::IconSize, 50);
        wait([&] { return layout(true); }, "Dock size, spacing, bottom gap or right alignment did not preview");
        const auto icons = visible(L"VitraDockArt");
        bool below = false;
        int remaining = 512;
        for (auto next = GetWindow(editor, GW_HWNDNEXT); next && remaining--; next = GetWindow(next, GW_HWNDNEXT)) {
            if (next == icons) { below = true; break; }
        }
        require(below, "Dock icon overlay obscured settings after resize");
    }

    void resetDock(HWND editor) const
    {
        if (!IsWindowVisible(GetDlgItem(editor, Editor::IconSize))) send(GetDlgItem(editor, Editor::DockPage), BM_CLICK);
        send(GetDlgItem(editor, Editor::Reset), BM_CLICK);
        wait([&] { return layout(false); }, "reset did not restore default Dock geometry");
    }

    void close() const
    {
        require(reinterpret_cast<UINT_PTR>(GetPropW(panel, L"TestConsentRequests")) == 1,
                "editing or stopping requested capture again");
        post(panel, WM_CLOSE, 0);
        DWORD code{};
        require(WaitForSingleObject(child.hProcess, 5000) == WAIT_OBJECT_0 &&
                GetExitCodeProcess(child.hProcess, &code) && code == 0, "unclean host exit");
    }
};

void checkFailedSave(const Host& app, HWND editor, const fs::path& profile,
                     const std::string& saved, UINT_PTR original)
{
    // Deny the real store access to its own writer lock, without changing
    // permissions or introducing a failure flag in the production path.
    struct Lock {
        HANDLE file;
        ~Lock() { if (file != INVALID_HANDLE_VALUE) CloseHandle(file); }
    } lock{CreateFileW((profile.wstring() + L".lock").c_str(), GENERIC_READ, 0, nullptr,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
    require(lock.file != INVALID_HANDLE_VALUE, "could not hold the profile lock");
    const auto apply = GetDlgItem(editor, Editor::Apply);
    post(apply, BM_CLICK, 0);
    app.wait([&] {
        return app.showing(original) && IsWindowVisible(editor) && IsWindowEnabled(apply) &&
               send(GetDlgItem(editor, Editor::Transparency), TBM_GETPOS) == original;
    }, "failed save did not restore the material and editable controls");
    require(readProfile(profile) == saved, "failed save changed the profile");
    post(editor, WM_KEYDOWN, VK_ESCAPE);
    app.wait([&] { return !app.visible(Editor::className) && app.showing(original); },
             "could not dismiss editor after failed save");
}

void run(const wchar_t* exe, bool dock, const fs::path& settings, const fs::path& image,
         const fs::path& dockImage = {})
{
    const auto profile = settings / (dock ? L"dock-materials.json" : L"glass-materials.json");
    constexpr int initial = 895, first = 625, second = 750;
    std::string saved;
    {
        Host app(exe, dock);
        app.start(initial);
        auto editor = app.open(initial);
        if (dock) require(SetPropW(app.panel, L"TestPrintEditor", reinterpret_cast<HANDLE>(UINT_PTR(first + 1))),
                          "could not request a synthetic client print");
        app.preview(editor, first);
        if (dock) {
            savePreview(settings.parent_path() / L"editor.bmp", image);
            app.customize(editor, true);
            savePreview(settings.parent_path() / L"dock-settings.bmp", dockImage);
            send(GetDlgItem(editor, Editor::MaterialPage), BM_CLICK);
            require(IsWindowVisible(GetDlgItem(editor, Editor::Transparency)) &&
                    !IsWindowVisible(GetDlgItem(editor, Editor::IconSize)), "Dock navigation lost material page");
        }
        const auto compare = GetDlgItem(editor, Editor::Compare);
        post(compare, BM_CLICK, 0);
        app.wait([&] { return app.showing(initial) && (!dock || app.layout(false)); },
                 "compare did not reveal the original");
        post(compare, BM_CLICK, 0);
        app.wait([&] { return app.showing(first) && (!dock || app.layout(true)); },
                 "compare discarded the pending preview");
        require(!fs::exists(profile), "preview wrote the profile");
        // The first close asks whether to discard. It must leave the draft active.
        send(editor, WM_CLOSE);
        require(IsWindowVisible(editor) && app.showing(first), "dirty close skipped confirmation");
        post(editor, WM_KEYDOWN, VK_ESCAPE);
        app.wait([&] { return !app.visible(Editor::className) && app.showing(initial) && (!dock || app.layout(false)); },
                 "Escape failed to restore the original");
        require(!fs::exists(profile), "cancel wrote the profile");

        editor = app.open(initial);
        app.preview(editor, first);
        if (dock) app.customize(editor, false);
        post(GetDlgItem(editor, Editor::Apply), BM_CLICK, 0);
        app.wait([&] {
            if (app.visible(Editor::className) || !app.showing(first)) return false;
            saved = readProfile(profile);
            return saved.find("\"profiles\"") != std::string::npos &&
                   saved.find("\"transparency\": 0.625") != std::string::npos;
        }, "first Apply did not commit JSON and close the editor");
        if (dock) {
            require(app.layout(true) && saved.find("\"version\": 4") != std::string::npos &&
                    saved.find("\"edge\": 0") != std::string::npos &&
                    saved.find("\"theme\": 1") != std::string::npos &&
                    saved.find("\"intensity\": 68") != std::string::npos &&
                    saved.find("\"visibility\": 0") != std::string::npos, "Dock settings missing in v4");
        }

        editor = app.open(first);
        app.preview(editor, second);
        if (dock) app.resetDock(editor);
        post(GetDlgItem(editor, Editor::Undo), BM_CLICK, 0);
        app.wait([&] { return app.showing(first) && (!dock || app.layout(true)); },
                 "editor undo did not restore the last commit");
        require(readProfile(profile) == saved, "editor undo changed the profile");
        if (dock) send(GetDlgItem(editor, Editor::MaterialPage), BM_CLICK);
        app.preview(editor, second);
        if (dock) {
            app.resetDock(editor);
            send(GetDlgItem(editor, Editor::Avoid), BM_CLICK);
        }
        post(GetDlgItem(editor, Editor::Apply), BM_CLICK, 0);
        app.wait([&] {
            const auto updated = readProfile(profile);
            return !app.visible(Editor::className) && app.showing(second) &&
                   updated.find("\"transparency\": 0.75") != std::string::npos &&
                   (!dock || (app.layout(false) && updated.find("\"visibility\": 2") != std::string::npos));
        }, "second Apply did not update JSON");
        post(app.panel, WM_KEYDOWN, VK_F3);
        app.wait([&] { return app.showing(first) && (!dock || app.layout(true)) && readProfile(profile) == saved; },
                 "F3 did not revert both the material and JSON");
        app.close();
    }
    {
        Host app(exe, dock);
        app.start(first);
        if (dock) app.wait([&] { return app.layout(true); }, "restart did not restore the right-aligned Dock");
        auto editor = app.open(first);
        app.preview(editor, second);
        if (dock) app.resetDock(editor);
        checkFailedSave(app, editor, profile, saved, first);
        if (dock) app.wait([&] { return app.layout(true); }, "writer lock did not roll back the Dock preview");
        editor = app.open(first);
        app.preview(editor, second);
        post(dock ? GetDlgItem(editor, Editor::Transparency) : app.panel, WM_KEYDOWN, '3');
        app.wait([&] {
            BYTE alpha{};
            DWORD affinity{};
            return !app.visible(Editor::className) && !app.visible(app.surface) && IsWindowVisible(app.panel) &&
                   GetLayeredWindowAttributes(app.panel, nullptr, &alpha, nullptr) && alpha == 255 &&
                   (!GetWindowDisplayAffinity(app.panel, &affinity) || affinity == WDA_NONE);
        }, "stop did not dismiss the editor and retire the synthetic session");
        require(readProfile(profile) == saved, "stopping the preview saved an unapplied draft");
        if (dock) {
            editor = app.open(0, true);
            app.resetDock(editor);
            require(!app.visible(app.surface) && readProfile(profile) == saved, "solid preview acquired capture or saved");
            post(GetDlgItem(editor, Editor::Apply), BM_CLICK, 0);
            app.wait([&] {
                const auto updated = readProfile(profile);
                return !app.visible(Editor::className) && app.layout(false) &&
                       updated.find("\"icon_dip\": 44") != std::string::npos &&
                       updated.find("\"transparency\": 0.625") != std::string::npos;
            }, "solid settings did not preserve committed optics");
        } else {
            send(app.panel, WM_KEYDOWN, VK_F2);
        }
        // Cover two scheduled state checks so a deferred restart cannot
        // pass simply because the stop handler hid its windows immediately.
        const auto until = GetTickCount64() + 500;
        app.wait([&] {
            require(!app.visible(Editor::className) && !app.visible(app.surface) && IsWindowVisible(app.panel),
                    "F2 escaped the solid fallback without consent");
            return GetTickCount64() >= until;
        }, "solid mode check timed out");
        app.close();
        if (!dock) require(readProfile(profile) == saved, "solid Glass changed saved optics");
    }
    {
        Host app(exe, dock);
        app.start(first);
        if (dock) app.wait([&] { return app.layout(false); }, "solid layout change did not survive restart");
        post(app.panel, WM_KEYDOWN, '2');
        app.wait([&] { return app.showing(670); }, "could not switch to the separate frost preset");
        auto editor = app.open(670);
        require(!IsWindowEnabled(GetDlgItem(editor, Editor::Refraction)) &&
                !IsWindowEnabled(GetDlgItem(editor, Editor::Dispersion)), "frost allowed clear-only controls");
        app.preview(editor, second);
        post(GetDlgItem(editor, Editor::Reset), BM_CLICK, 0);
        app.wait([&] { return app.showing(670); }, "reset did not restore the frost default");
        app.preview(editor, second);
        post(GetDlgItem(editor, Editor::Apply), BM_CLICK, 0);
        app.wait([&] {
            return !app.visible(Editor::className) && app.showing(second) &&
                   readProfile(profile).find("\"selected\": \"frost\"") != std::string::npos;
        }, "applying frost did not persist its selection");
        app.close();
    }
    {
        Host app(exe, dock);
        app.start(second);
        post(app.panel, WM_KEYDOWN, '1');
        app.wait([&] { return app.showing(first); }, "frost changed the clear preset");
        app.close();
    }
    std::puts("Material preset isolation, dirty close, frost reset and startup selection passed");
}

// All fault flags are interpreted by tests/synthetic_monitor.cpp only.
// Reuse the same process harness and settings editor as the transaction tests.
void recovery(const wchar_t* exe, const fs::path& dir)
{
    require(fs::create_directory(dir) && SetEnvironmentVariableW(L"VITRA_SYNTHETIC_RECOVERY", L"1"),
            "could not isolate recovery script");
    const auto marker = dir / L"dock-startup.pending";
    const auto config = dir / L"dock-materials.json";
    const auto close = [](Host& app) {
        post(app.panel, WM_CLOSE, 0);
        DWORD code{};
        require(WaitForSingleObject(app.child.hProcess, 5000) == WAIT_OBJECT_0 &&
                GetExitCodeProcess(app.child.hProcess, &code) && !code, "recovery shutdown failed");
    };
    { std::ofstream(marker) << '2'; }
    for (bool manual : {false, true}) {
        Host app(exe, true, manual);
        app.wait([&] {
            app.panel = app.visible(app.panelClass);
            return app.panel && GetPropW(app.panel, L"TestRecovery") && !fs::exists(marker);
        }, "safe mode did not start through recovery");
        const auto editor = app.open(0, true);
        require(!app.visible(app.surface) && !GetPropW(app.panel, L"TestConsentRequests"),
                "safe mode requested capture");
        send(editor, WM_COMMAND, IDCANCEL);
        close(app);
    }
    std::puts("Recovery: two failed starts and explicit safe mode stayed solid");

    Host app(exe, true);
    app.start(895);
    HWND panel = app.panel;
    const auto property = [&](const wchar_t* name) { return reinterpret_cast<UINT_PTR>(GetPropW(panel, name)); };
    const auto stopped = [&] {
        DWORD affinity{};
        BYTE alpha{};
        return !app.visible(app.surface) && GetLayeredWindowAttributes(panel, nullptr, &alpha, nullptr) &&
               alpha == 255 && (!GetWindowDisplayAffinity(panel, &affinity) || affinity == WDA_NONE);
    };
    ULONGLONG slowestInput{};
    const auto resume = [&](ULONGLONG released = 0) {
        auto approvals = property(L"TestConsentRequests");
        post(panel, WM_KEYDOWN, VK_F5);
        if (released) {
            app.wait([&] { return property(L"TestConsentRequests") == approvals + 1; },
                     "visible Dock did not process F5");
            slowestInput = std::max(slowestInput, GetTickCount64() - released);
            require(slowestInput <= 2000, "fullscreen release to F5 handling exceeded 2 seconds");
        }
        app.wait([&] { return app.showing(895) && property(L"TestConsentRequests") == approvals + 1; },
                 "explicit retry did not obtain a fresh source");
    };
    const auto hold = [&](const wchar_t* name) {
        require(SetPropW(panel, name, panel), "could not arm synthetic event");
    };
    auto editor = app.open(895);
    app.customize(editor, false);
    post(editor, WM_KEYDOWN, VK_F4);
    app.wait([&] { return stopped() && !app.visible(Editor::className); }, "F4 did not retire the draft and source");
    app.wait([&] {
        wchar_t title[128]{};
        GetWindowTextW(panel, title, ARRAYSIZE(title));
        return stopped() && wcsstr(title, L"已停采 1/1");
    }, "main Dock failed to report local stop after retirement");
    std::puts("Recovery: F4 receipt visible after worker retirement");
    const auto reads = property(L"TestFrameReads");
    require(reads && !fs::exists(config), "presentation saved a draft or lacked prior frames");
    send(panel, WM_WTSSESSION_CHANGE, WTS_SESSION_LOCK);
    send(panel, WM_WTSSESSION_CHANGE, WTS_SESSION_UNLOCK);
    send(panel, WM_KEYDOWN, '1');
    send(panel, WM_KEYDOWN, VK_F5);
    const auto until = GetTickCount64() + 500;
    app.wait([&] { return GetTickCount64() >= until; }, "could not observe presentation mode");
    require(stopped() && reads == property(L"TestFrameReads") && property(L"TestConsentRequests") == 1,
            "presentation read a frame or reopened a source");
    send(panel, WM_KEYDOWN, VK_F4);
    require(stopped(), "presentation exit did not stay solid");
    resume();
    std::puts("Recovery: presentation survived unlock, no new frame reads, explicit resume passed");

    ULONGLONG slowest{};
    for (int i = 0; i < 10; ++i) {
        for (int event = 0; event < 5; ++event) {
            const auto start = GetTickCount64();
            const auto approvals = property(L"TestConsentRequests");
            switch (event) {
            case 0: hold(L"TestDeviceRemoved"); break;
            case 1: send(panel, WM_POWERBROADCAST, PBT_APMSUSPEND); break;
            case 2: send(panel, WM_WTSSESSION_CHANGE, WTS_SESSION_LOCK); break;
            case 3: send(panel, WM_DISPLAYCHANGE, 32); break;
            case 4: hold(L"TestFullscreen"); break;
            }
            app.wait([&] { return !app.visible(app.surface); }, "fault left old surface visible");
            slowest = std::max(slowest, GetTickCount64() - start);
            require(slowest <= 2000, "clearing old pixels exceeded 2 seconds");
            app.wait(stopped, "session failed to retire after a blocker");
            const auto stoppedReads = property(L"TestFrameReads");
            const auto released = GetTickCount64();
            if (event == 1) send(panel, WM_POWERBROADCAST, PBT_APMRESUMEAUTOMATIC);
            if (event == 2) send(panel, WM_WTSSESSION_CHANGE, WTS_SESSION_UNLOCK);
            if (event == 4) RemovePropW(panel, L"TestFullscreen");
            app.wait([&] { return IsWindowVisible(panel) && app.visible(L"VitraDockArt") && app.layout(false); },
                     "solid Dock did not recover its committed position");
            require(GetTickCount64() - released <= 2000 && stopped() && stoppedReads == property(L"TestFrameReads") &&
                    approvals == property(L"TestConsentRequests"), "stale frame, delayed reveal or implicit consent");
            resume(event == 4 ? released : 0);
        }
    }
    std::printf("Recovery: device, sleep, lock, display and fullscreen x10, worst clear=%llu ms, "
                "fullscreen release to F5=%llu ms\n", slowest, slowestInput);
    editor = app.open(895);
    app.preview(editor, 625);
    post(GetDlgItem(editor, Editor::Apply), BM_CLICK, 0);
    app.wait([&] { return !app.visible(Editor::className) && !readProfile(config).empty(); }, "baseline save failed");
    close(app);
    const auto saved = readProfile(config);
    for (int i = 0; i < 10; ++i) {
        Host victim(exe, true);
        victim.start(625);
        auto edit = victim.open(625);
        victim.preview(edit, 750);
        const auto began = GetTickCount64();
        require(TerminateProcess(victim.child.hProcess, 90) &&
                WaitForSingleObject(victim.child.hProcess, 2000) == WAIT_OBJECT_0 &&
                !victim.visible(victim.surface) && !victim.visible(victim.panelClass) &&
                GetTickCount64() - began <= 2000, "interrupted process left a stale visual");
        require(readProfile(config) == saved, "killed preview overwrote committed configuration");
    }
    Host finalApp(exe, true);
    finalApp.start(625);
    close(finalApp);
    std::puts("Recovery: killed synthetic preview x10 preserved committed configuration");
    fs::remove(config);
    fs::remove(config.wstring() + L".bak");
    fs::remove(config.wstring() + L".lock");
}

bool atEdge(HWND panel, int edge)
{
    MONITORINFO info{sizeof(info)};
    RECT p{};
    if (!GetMonitorInfoW(MonitorFromWindow(panel, MONITOR_DEFAULTTONULL), &info) ||
        !GetWindowRect(panel, &p) || ((p.bottom - p.top) > (p.right - p.left)) != (edge >= 2)) return false;
    const auto& a = info.rcWork;
    const LONG gaps[]{a.bottom - p.bottom, p.top - a.top, p.left - a.left, a.right - p.right};
    return gaps[edge] >= 0 && gaps[edge] < MulDiv(48, GetDpiForWindow(panel), 96);
}

void staticEdges(const wchar_t* exe, const fs::path& dir)
{
    require(fs::create_directory(dir) && SetEnvironmentVariableW(L"VITRA_SYNTHETIC_RECOVERY", L"1") &&
            SetEnvironmentVariableW(L"VITRA_TEST_STATIC_EDGE", L"1"), "isolate static edge test");
    Host app(exe, true);
    app.start(895);
    const HWND panel = app.panel;
    const auto value = [&](PCWSTR name) { return reinterpret_cast<UINT_PTR>(GetPropW(panel, name)); };
    const auto editor = app.open(895);
    send(GetDlgItem(editor, Editor::DockPage), BM_CLICK);
    // One seed per source, then complete silence. Unlike the periodic session
    // test, no stray frame can rescue an incorrectly reused strip.
    UINT_PTR seeds{};
    for (const int edge : {0, 1, 2, 3, 0, 1, 2, 3}) {
        if (seeds) send(GetDlgItem(editor, Editor::EdgeBottom + edge), BM_CLICK);
        ++seeds;
        app.wait([&] {
            BYTE alpha{};
            return atEdge(panel, edge) && app.showing(895) &&
                   GetLayeredWindowAttributes(panel, nullptr, &alpha, nullptr) && alpha == 1 &&
                   value(L"TestStaticSources") == seeds && value(L"TestFrameReads") == seeds;
        }, "static edge did not present exactly one new seed");
    }
    // Editing within the current strip must reuse that seed indefinitely.
    slide(editor, Editor::IconSize, 50);
    app.wait([&] { return value(L"TestDockIconSize") == 51 && app.showing(895); }, "static resize failed");
    require(value(L"TestFrameReads") == seeds && value(L"TestStaticSources") == seeds, "stale source reopened");

    require(SetPropW(panel, L"TestSuppressSeed", panel), "suppress next seed");
    send(GetDlgItem(editor, Editor::EdgeBottom), BM_CLICK);
    app.wait([&] { return value(L"TestStaticSources") == seeds + 1; }, "missing edge source");
    const auto start = GetTickCount64();
    app.wait([&] {
        BYTE alpha{};
        DWORD affinity{};
        require(!app.visible(app.surface) && GetLayeredWindowAttributes(panel, nullptr, &alpha, nullptr) &&
                alpha == 255, "old strip became visible while waiting for a new seed");
        return !app.visible(Editor::className) && IsWindowVisible(panel) && app.visible(L"VitraDockArt") &&
               atEdge(panel, 0) && (!GetWindowDisplayAffinity(panel, &affinity) || affinity == WDA_NONE);
    }, "missing seed never returned to solid Dock");
    const auto elapsed = GetTickCount64() - start;
    require(elapsed <= 2000 && value(L"TestFrameReads") == seeds && value(L"TestStaticSources") == seeds + 1,
            "late timeout, spurious frame or silent capture retry");
    app.close();
    require(!fs::exists(dir / L"dock-materials.json"), "timed-out preview overwrote settings");
    fs::remove(dir / L"dock-materials.json.lock");
    std::printf("Static Dock: bottom/top/left/right x2, 8 one-frame sources, missing seed retired in %llu ms\n",
                elapsed);
}

void session(const wchar_t* exe, const fs::path& dir)
{
    require(fs::create_directory(dir) && SetEnvironmentVariableW(L"VITRA_SYNTHETIC_RECOVERY", L"1") &&
            SetEnvironmentVariableW(L"VITRA_TEST_ALLOW_REVEAL", L"2"), "isolate opt-in grant");
    Host app(exe, true);
    app.start(895);
    HWND panel = app.panel;
    const auto value = [&](PCWSTR name) { return reinterpret_cast<UINT_PTR>(GetPropW(panel, name)); };
    const auto mark = [&](PCWSTR name, UINT_PTR n = 1) {
        require(SetPropW(panel, name, reinterpret_cast<HANDLE>(n)), "mark synthetic event");
    };
    const auto retired = [&] {
        DWORD affinity{};
        return !app.visible(app.surface) &&
            (!GetWindowDisplayAffinity(panel, &affinity) || affinity == WDA_NONE);
    };
    const auto prompts = [&] { return value(L"TestConsentRequests"); };
    const auto reads = [&] { return value(L"TestFrameReads"); };
    const auto pauseCheck = [&] {
        app.wait(retired, "old worker not retired");
        const auto before = reads();
        Sleep(300);
        require(retired() && reads() == before, "frames continued while stopped");
    };
    auto editor = app.open(895);
    const auto dispersion = GetDlgItem(editor, Editor::Dispersion);
    slide(editor, Editor::Dispersion, 338);
    for (int ticks : {249, 250, 500, 45}) {
        slide(editor, Editor::Blur, ticks);
        require(!!IsWindowEnabled(dispersion) == (ticks < 250) && send(dispersion, TBM_GETPOS) == 338,
                "dispersion threshold lost value or failed to update");
    }
    slide(editor, Editor::Refraction, 0);
    require(!IsWindowEnabled(dispersion), "zero refraction left dispersion active");
    slide(editor, Editor::Refraction, 190);
    send(GetDlgItem(editor, Editor::DockPage), BM_CLICK);
    for (int edge : {1, 3, 0, 2}) {
        send(GetDlgItem(editor, Editor::EdgeBottom + edge), BM_CLICK);
        app.wait([&] { return atEdge(panel, edge) && app.showing(895); }, "edge preview misplaced or stale");
    }
    mark(L"TestDockEdge", 3);
    send(GetDlgItem(editor, Editor::Thumbnails), BM_CLICK);
    send(GetDlgItem(editor, Editor::AutoHide), BM_CLICK);
    post(GetDlgItem(editor, Editor::Apply), BM_CLICK, 0);
    const auto file = dir / L"dock-materials.json";
    app.wait([&] { return !app.visible(Editor::className) && value(L"TestSavedVisibility") == 2; },
             "save edge and auto hide");
    const auto saved = readProfile(file);
    require(saved.find("\"edge\": 2") != saved.npos && saved.find("\"window_behavior\": 2") != saved.npos,
            "edge or window interaction not persisted");
    send(panel, WM_KEYDOWN, '2');
    app.wait([&] { return app.showing(670); }, "choose frost");
    const auto hide = [&] {
        RemovePropW(panel, L"TestDockEdge");
        app.wait([&] { return !IsWindowVisible(panel); }, "auto-hide failed");
        pauseCheck();
    };
    hide();
    const auto before = reads();
    mark(L"TestDockEdge", 5);
    pauseCheck();
    require(!IsWindowVisible(panel) && reads() == before, "missing pointer resumed capture");
    mark(L"TestDockEdge", 3);
    app.wait([&] { return app.showing(670) && reads() > before; }, "edge did not restart frost");
    mark(L"TestFullscreen");
    app.wait([&] { return !IsWindowVisible(panel); }, "fullscreen did not hide Dock");
    pauseCheck();
    RemovePropW(panel, L"TestFullscreen");
    app.wait([&] { return app.showing(670); }, "fullscreen resume");
    mark(L"TestDeviceRemoved");
    const auto last = reads();
    app.wait([&] { return !value(L"TestDeviceRemoved") && app.showing(670) && reads() > last; },
             "one-shot device rebuild");
    require(prompts() == 1, "opt-in asked again");
    hide();
    send(panel, WM_KEYDOWN, '3');
    mark(L"TestDockEdge", 3);
    app.wait([&] { return IsWindowVisible(panel); }, "reveal after stop");
    pauseCheck();
    require(prompts() == 1, "revoke led to prompt");
    send(panel, WM_KEYDOWN, '1');
    app.wait([&] { return app.showing(895) && prompts() == 2; }, "stop did not revoke");
    send(panel, WM_WTSSESSION_CHANGE, WTS_SESSION_LOCK);
    send(panel, WM_WTSSESSION_CHANGE, WTS_SESSION_UNLOCK);
    pauseCheck();
    require(prompts() == 2, "unlock acquired consent");
    send(panel, WM_KEYDOWN, '1');
    app.wait([&] { return app.showing(895) && prompts() == 3; }, "lock did not revoke");
    send(panel, WM_KEYDOWN, VK_F4);
    send(panel, WM_KEYDOWN, '2');
    pauseCheck();
    send(panel, WM_KEYDOWN, VK_F4);
    pauseCheck();
    require(prompts() == 3, "presentation reused grant");
    post(panel, WM_CLOSE, 0);
    require(WaitForSingleObject(app.child.hProcess, 5000) == WAIT_OBJECT_0, "session exit");
    // Start a different process with the narrower option. A valid profile
    // must never be enough to recreate the previous process's broader grant.
    require(SetEnvironmentVariableW(L"VITRA_TEST_ALLOW_REVEAL", L"1"), "narrow policy");
    Host reveal(exe, true);
    reveal.start(895);
    panel = reveal.panel;
    mark(L"TestDockEdge", 3);
    editor = reveal.open(895);
    send(GetDlgItem(editor, Editor::DockPage), BM_CLICK);
    require(send(GetDlgItem(editor, Editor::EdgeLeft), BM_GETCHECK) == BST_CHECKED &&
            send(GetDlgItem(editor, Editor::Thumbnails), BM_GETCHECK) == BST_CHECKED,
            "new process did not restore side and window policy");
    send(GetDlgItem(editor, Editor::Avoid), BM_CLICK);
    post(GetDlgItem(editor, Editor::Apply), BM_CLICK, 0);
    reveal.wait([&] { return !reveal.visible(Editor::className) && value(L"TestSavedVisibility") == 3; },
                "maximized avoidance not saved");
    RemovePropW(panel, L"TestDockEdge");
    mark(L"TestMaximized");
    reveal.wait([&] { return !IsWindowVisible(panel) && !reveal.visible(reveal.surface); },
                "maximized window did not trigger stop");
    const auto pausedAt = reads();
    RemovePropW(panel, L"TestMaximized");
    reveal.wait([&] { return reveal.showing(895) && reads() > pausedAt; }, "maximized avoidance did not resume");
    mark(L"TestFullscreen");
    reveal.wait([&] { return !IsWindowVisible(panel) && !reveal.visible(reveal.surface); }, "fullscreen stop");
    RemovePropW(panel, L"TestFullscreen");
    reveal.wait([&] { return IsWindowVisible(panel); }, "fullscreen release");
    const auto frozen = reads();
    Sleep(500);
    require(frozen == reads() && !reveal.visible(reveal.surface) && prompts() == 1, "narrow grant covered fullscreen");
    reveal.close();
    std::puts("Dock reveal policy: restart, maximized avoidance and fullscreen isolation passed");
    fs::remove(file);
    fs::remove(file.wstring() + L".bak");
    fs::remove(file.wstring() + L".lock");
    std::puts("Dock session: blur gating, four edges, new frost frames, fullscreen, device, stop, lock and presentation passed");
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    const bool recover = argc == 3 && !lstrcmpW(argv[2], L"--recovery");
    const bool optIn = argc == 3 && !lstrcmpW(argv[2], L"--session");
    const bool staticEdge = argc == 3 && !lstrcmpW(argv[2], L"--static-edge");
    if (argc != 5 && !recover && !optIn && !staticEdge) return 2;
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try {
        const auto root = fs::current_path() / (L"material-test-" + std::to_wstring(GetCurrentProcessId()) +
                                               L"-" + std::to_wstring(GetTickCount64()));
        require(fs::create_directory(root) && SetEnvironmentVariableW(L"LOCALAPPDATA", root.c_str()),
                "could not isolate material profiles");
        const auto settings = root / L"Vitra";
        if (recover || optIn || staticEdge) {
            if (recover) recovery(argv[1], settings);
            else if (staticEdge) staticEdges(argv[1], settings);
            else session(argv[1], settings);
            fs::remove(settings / L"display-links.v1.lock");
            fs::remove(settings);
            fs::remove(root);
            return 0;
        }
        run(argv[1], true, settings, argv[3], argv[4]);
        std::puts("Unified settings: joint preview, layout rollback, visibility, restart and solid editing passed");
        std::puts("Dock material preview, compare, cancel, apply, undo, restart, failed save and stop passed");
        run(argv[2], false, settings, argv[3]);
        std::puts("Glass material preview, compare, cancel, apply, undo, restart, failed save and stop passed");
        for (auto name : {L"dock-materials.json", L"glass-materials.json"}) {
            const auto profile = settings / name;
            fs::remove(profile);
            fs::remove(profile.wstring() + L".bak");
            fs::remove(profile.wstring() + L".lock");
        }
        fs::remove(settings / L"display-links.v1.lock");
        fs::remove(settings);
        fs::remove(root);
        return 0;
    } catch (const fs::filesystem_error& e) {
        std::fprintf(stderr, "Material editor: isolated profile error: %s\n", e.what());
        return 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Material editor: %s\n", e.what());
        return 1;
    }
}
