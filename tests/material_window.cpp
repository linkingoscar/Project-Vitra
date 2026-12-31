// Drive only the two link-time synthetic hosts. Never sample the desktop or
// automate system dialogs. All settings live under a fresh test profile.
#include "material_editor.h"
#include <commctrl.h>

#include <algorithm>
#include <cstdio>
#include <cstdint>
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

    Host(const wchar_t* path, bool dock) : panelClass(dock ? L"VitraDockPanel" : L"VitraDesktopPanel"),
                                         surface(dock ? L"VitraDockSurface" : L"VitraDesktopSurface")
    {
        require(lstrcmpiW(fs::path(path).filename().c_str(),
                          dock ? L"VitraDockSynthetic.exe" : L"VitraGlassSynthetic.exe") == 0,
                "expected a synthetic host");
        std::wstring command = L"\"" + std::wstring(path) + L"\"";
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

    HWND open(UINT_PTR expected) const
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
        auto slider = GetDlgItem(editor, Editor::Transparency);
        send(slider, TBM_SETPOS, TRUE, value);
        post(editor, WM_HSCROLL, MAKEWPARAM(TB_THUMBTRACK, value), reinterpret_cast<LPARAM>(slider));
        wait([&] { return showing(value); }, "slider did not preview on the live panel");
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

void run(const wchar_t* exe, bool dock, const fs::path& settings, const fs::path& image)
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
            const auto bmp = settings.parent_path() / L"editor.bmp";
            require(fs::is_regular_file(bmp) && fs::file_size(bmp) > 1000, "editor client print empty");
            fs::copy_file(bmp, image, fs::copy_options::overwrite_existing);
            fs::remove(bmp);
        }
        const auto compare = GetDlgItem(editor, Editor::Compare);
        post(compare, BM_CLICK, 0);
        app.wait([&] { return app.showing(initial); }, "compare did not reveal the original");
        post(compare, BM_CLICK, 0);
        app.wait([&] { return app.showing(first); }, "compare discarded the pending preview");
        require(!fs::exists(profile), "preview wrote the profile");
        // The first close asks whether to discard. It must leave the draft active.
        send(editor, WM_CLOSE);
        require(IsWindowVisible(editor) && app.showing(first), "dirty close skipped confirmation");
        post(editor, WM_KEYDOWN, VK_ESCAPE);
        app.wait([&] { return !app.visible(Editor::className) && app.showing(initial); },
                 "Escape failed to restore the original");
        require(!fs::exists(profile), "cancel wrote the profile");

        editor = app.open(initial);
        app.preview(editor, first);
        post(GetDlgItem(editor, Editor::Apply), BM_CLICK, 0);
        app.wait([&] {
            if (app.visible(Editor::className) || !app.showing(first)) return false;
            saved = readProfile(profile);
            return saved.find("\"profiles\"") != std::string::npos &&
                   saved.find("\"transparency\": 0.625") != std::string::npos;
        }, "first Apply did not commit JSON and close the editor");

        editor = app.open(first);
        app.preview(editor, second);
        post(GetDlgItem(editor, Editor::Undo), BM_CLICK, 0);
        app.wait([&] { return app.showing(first); }, "editor undo did not restore the last commit");
        require(readProfile(profile) == saved, "editor undo changed the profile");
        app.preview(editor, second);
        post(GetDlgItem(editor, Editor::Apply), BM_CLICK, 0);
        app.wait([&] {
            return !app.visible(Editor::className) && app.showing(second) &&
                   readProfile(profile).find("\"transparency\": 0.75") != std::string::npos;
        }, "second Apply did not update JSON");
        post(app.panel, WM_KEYDOWN, VK_F3);
        app.wait([&] { return app.showing(first) && readProfile(profile) == saved; },
                 "F3 did not revert both the material and JSON");
        app.close();
    }
    {
        Host app(exe, dock);
        app.start(first);
        auto editor = app.open(first);
        app.preview(editor, second);
        checkFailedSave(app, editor, profile, saved, first);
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
        send(app.panel, WM_KEYDOWN, VK_F2);
        // Cover two scheduled state checks so a deferred restart cannot
        // pass simply because the stop handler hid its windows immediately.
        const auto until = GetTickCount64() + 500;
        app.wait([&] {
            require(!app.visible(Editor::className) && !app.visible(app.surface) && IsWindowVisible(app.panel),
                    "F2 escaped the solid fallback without consent");
            return GetTickCount64() >= until;
        }, "solid mode check timed out");
        app.close();
        require(readProfile(profile) == saved, "stopping the preview saved an unapplied draft");
    }
    {
        Host app(exe, dock);
        app.start(first);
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

} // namespace

int wmain(int argc, wchar_t** argv)
{
    if (argc != 4) return 2;
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try {
        const auto root = fs::current_path() / (L"material-test-" + std::to_wstring(GetCurrentProcessId()) +
                                               L"-" + std::to_wstring(GetTickCount64()));
        require(fs::create_directory(root) && SetEnvironmentVariableW(L"LOCALAPPDATA", root.c_str()),
                "could not isolate material profiles");
        const auto settings = root / L"Vitra";
        run(argv[1], true, settings, argv[3]);
        std::puts("Dock material preview, compare, cancel, apply, undo, restart, failed save and stop passed");
        run(argv[2], false, settings, argv[3]);
        std::puts("Glass material preview, compare, cancel, apply, undo, restart, failed save and stop passed");
        for (auto name : {L"dock-materials.json", L"glass-materials.json"}) {
            const auto profile = settings / name;
            fs::remove(profile);
            fs::remove(profile.wstring() + L".bak");
            fs::remove(profile.wstring() + L".lock");
        }
        fs::remove(settings);
        fs::remove(root);
        return 0;
    } catch (const fs::filesystem_error&) {
        std::fputs("Material editor: isolated profile error\n", stderr);
        return 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Material editor: %s\n", e.what());
        return 1;
    }
}
