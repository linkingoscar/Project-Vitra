#pragma once
// Shared cross-process fixture. The owner always starts with an isolated
// LOCALAPPDATA root and only the synthetic host can satisfy the ready checks.
#include "../../e13/i/profile_cleanup.h"
#include "display_probe.h"
#include <cstdio>
#include <exception>
#include <stdexcept>
#include <string_view>

namespace desktop_fixture {
namespace fs = std::filesystem;

inline void require(bool condition, const char* reason)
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
} // namespace desktop_fixture
