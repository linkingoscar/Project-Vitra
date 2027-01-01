// Only launch the synthetic host with private profiles. No global input,
// Explorer tray interaction or desktop capture is required for activation.
#include "../../e13/i/profile_cleanup.h"
#include "display_probe.h"
#include <cstdio>
#include <exception>
#include <stdexcept>
#include <string_view>

namespace {
namespace fs = std::filesystem;

void require(bool condition, const char* reason)
{
    if (!condition) throw std::runtime_error(reason);
}

struct Profile {
    const std::wstring tag;
    const fs::path root, settings;

    explicit Profile(const wchar_t* suffix)
        : tag(L"VitraInstance-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
              std::to_wstring(GetTickCount64()) + suffix),
          root(fs::canonical(fs::current_path()) / tag), settings(root / L"Vitra")
    {
        require(fs::create_directory(root), "cannot isolate instance profile");
    }

    ~Profile()
    {
        // Children unwind first. Never weaken the shared bounds, reparse
        // point or unfinished-journal checks to clean a failed scenario.
        if (std::uncaught_exceptions()) {
            try { dock_fixture::clearProfile(root, tag); } catch (...) {}
        }
    }

    bool settled() const
    {
        return fs::is_directory(settings) && !fs::exists(settings / L"dock-startup.pending") &&
               !fs::exists(settings / L"dock-startup.lock");
    }
};

struct Child {
    PROCESS_INFORMATION process{};
    HWND panel{};

    Child(const wchar_t* path, const Profile& profile, bool solid)
    {
        // Only this test process and its next child inherit the selected root.
        require(SetEnvironmentVariableW(L"LOCALAPPDATA", profile.root.c_str()) != FALSE,
                "cannot assign private LOCALAPPDATA");
        std::wstring command = L"\"" + std::wstring(path) + L"\"";
        if (solid) command += L" --solid";
        STARTUPINFOW startup{sizeof(startup)};
        require(CreateProcessW(path, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                               &startup, &process) != FALSE, "synthetic Dock creation failed");
        CloseHandle(process.hThread);
    }
    Child(const Child&) = delete;
    Child& operator=(const Child&) = delete;
    ~Child()
    {
        if (WaitForSingleObject(process.hProcess, 0) == WAIT_TIMEOUT) {
            TerminateProcess(process.hProcess, 1);
            WaitForSingleObject(process.hProcess, 2000);
        }
        CloseHandle(process.hProcess);
    }

    HWND visible(const wchar_t* type) const
    {
        HWND current{};
        while ((current = FindWindowExW(nullptr, current, type, nullptr))) {
            DWORD pid{};
            GetWindowThreadProcessId(current, &pid);
            if (pid == process.dwProcessId && IsWindowVisible(current)) return current;
        }
        return nullptr;
    }

    template<class Predicate>
    void wait(Predicate ready, const char* reason) const
    {
        const auto deadline = GetTickCount64() + 8000;
        for (;;) {
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
            if (ready()) return;
            require(GetTickCount64() < deadline, reason);
            require(MsgWaitForMultipleObjects(1, &process.hProcess, FALSE, 15, QS_ALLINPUT) != WAIT_OBJECT_0,
                    "owner exited early");
        }
    }

    UINT_PTR value(const wchar_t* name) const { return UINT_PTR(GetPropW(panel, name)); }
    bool caption(std::wstring_view suffix) const
    {
        wchar_t title[160]{};
        return panel && GetWindowTextW(panel, title, ARRAYSIZE(title)) &&
               std::wstring_view(title).ends_with(suffix);
    }

    void checkSolid(UINT_PTR requests) const
    {
        require(panel && visible(L"VitraDockPanel") == panel && visible(L"VitraDockArt") &&
                !visible(L"VitraDockSurface"), "original solid Dock was lost or resumed glass");
        require(!value(L"TestConsentRequests") && !value(L"TestFrameReads"), "unexpected capture");
        require(value(L"TestActivationCount") == requests, "activation count or profile mismatch");
    }

    void ready(const Profile& profile)
    {
        wait([&] {
            panel = visible(L"VitraDockPanel");
            return caption(L"纯色 · 已停止采集") && visible(L"VitraDockArt") &&
                   value(L"TestTrayVersion") && profile.settled();
        }, "owner never finished the initial solid command and startup journal");
        wait([&] { return value(L"TestActivationStage") == UINT_PTR(vitra::ActivationResult::Ready); },
             "missing primary activation lease on the UI thread");
        DWORD_PTR result{};
        require(SendMessageTimeoutW(panel, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 3000, &result) != 0,
                "initial solid command still pending");
        checkSolid(0);
    }

    void post(UINT message, WPARAM key = 0) const
    {
        require(panel && visible(L"VitraDockPanel") == panel &&
                PostMessageW(panel, message, key, 0), "owner unavailable");
    }

    void finish() const
    {
        if (panel) post(WM_CLOSE);
        else {
            const auto deadline = GetTickCount64() + 6000;
            while (WaitForSingleObject(process.hProcess, 10) == WAIT_TIMEOUT) {
                require(!visible(L"VitraDockPanel"), "duplicate opened its own panel");
                require(GetTickCount64() < deadline, "duplicate failed to exit");
            }
        }
        DWORD code{};
        require(WaitForSingleObject(process.hProcess, 6000) == WAIT_OBJECT_0 &&
                GetExitCodeProcess(process.hProcess, &code) && !code,
                panel ? "unclean owner exit" : "duplicate did not exit successfully");
    }
};

void duplicate(const wchar_t* path, const Profile& profile, const Child& owner, bool presentation,
               bool releaseNow = false)
{
    const auto before = owner.value(L"TestActivationCount");
    owner.checkSolid(before);
    // A before/after directory snapshot alone misses a transient startup
    // lock and a pending marker cleared again by a second initializer.
    struct Watch {
        HANDLE change;
        ~Watch() { if (change != INVALID_HANDLE_VALUE) FindCloseChangeNotification(change); }
    } watch{FindFirstChangeNotificationW(profile.settings.c_str(), FALSE,
              FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE)};
    require(watch.change != INVALID_HANDLE_VALUE, "cannot watch private settings");
    // Use --solid in normal operation. During F4 repeat the default launch,
    // which would otherwise request permission from a fresh instance.
    Child again(path, profile, !presentation);
    again.finish();
    if (releaseNow) {
        // Exit as soon as the second process has posted its intent, even
        // when the next 200 ms UI state check has not happened yet.
        owner.post(WM_KEYDOWN, VK_F4);
        owner.wait([&] { return !owner.caption(L"已停采 1/1"); }, "could not leave presentation");
    }
    using vitra::ActivationResult;
    owner.wait([&] { return owner.value(L"TestActivationStage") == UINT_PTR(ActivationResult::Received) ||
                            owner.value(L"TestActivationCount") > before; }, "no wake received");
    owner.wait([&] { return owner.value(L"TestActivationCount") > before; }, "activation routing stalled");
    const auto outcome = ActivationResult(owner.value(L"TestActivationResult"));
    require(outcome != ActivationResult::Expired, "expired activation signal");
    require(outcome != ActivationResult::Fullscreen, "fullscreen blocked activation");
    require(outcome != ActivationResult::Busy, "Dock interaction blocked activation");
    require(outcome == (presentation ? ActivationResult::Protected : ActivationResult::Focus),
            presentation ? "F4 did not block focus" : "host protection blocked activation");
    owner.checkSolid(before + 1);
    require(!presentation || releaseNow || owner.caption(L"已停采 1/1"), "activation released presentation");
    require(WaitForSingleObject(watch.change, 0) == WAIT_TIMEOUT && profile.settled(),
            "duplicate touched startup or profile files");
}

void exercise(const wchar_t* path)
{
    require(fs::path(path).filename() == L"VitraDockSynthetic.exe", "expected the synthetic Dock");
    require(SetEnvironmentVariableW(L"VITRA_TEST_TRAY", L"1") != FALSE, "cannot isolate tray");
    const Profile a(L"-A"), b(L"-B");
    {
        Child first(path, a, true);
        first.ready(a);
        duplicate(path, a, first, false);
        std::puts("I7 instance: duplicate exited 0, one focus request, no startup writes or capture");

        Child other(path, b, true);
        other.ready(b);
        duplicate(path, b, other, false);
        first.checkSolid(1);
        first.post(WM_KEYDOWN, VK_F4);
        first.wait([&] { return first.caption(L"已停采 1/1"); }, "presentation did not confirm local stop");
        duplicate(path, a, first, true);
        duplicate(path, a, first, true, true);
        duplicate(path, a, first, false);
        other.checkSolid(1);
        std::puts("I7 instance: F4 blocked activation, no replay on release, new intent accepted, profiles independent");

        first.finish();
        Child replacement(path, a, true);
        replacement.ready(a);
        duplicate(path, a, replacement, false);
        other.checkSolid(1);
        replacement.finish();
        other.finish();
    }
    require(dock_fixture::clearProfile(a.root, a.tag) && dock_fixture::clearProfile(b.root, b.tag),
            "instance cleanup found unfinished startup or locked settings");
    std::puts("I7 instance: clean exit, ownership reacquired, new activation and guarded cleanup passed");
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    if (argc != 2) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try {
        exercise(argv[1]);
    } catch (const fs::filesystem_error& e) {
        std::fprintf(stderr, "I7 instance: private filesystem error %d\n", e.code().value());
        return 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "I7 instance: %s\n", e.what());
        return 1;
    }
}
