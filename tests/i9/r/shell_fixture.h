#pragma once
#include "../../e15/i/host_fixture.h"
#include "../../../native/e15/u/internal.h"

namespace desktop_fixture {

// No global input and no Shell broadcasts. Only send to visible controls
// of the synthetic panel that the driver obtained from its own child.
class Integration {
public:
    using Item = vitra::e15::u::Item;
    HWND popup{};
    DWORD pid{};

    static DWORD owner(HWND window)
    {
        DWORD id{};
        if (window) GetWindowThreadProcessId(window, &id);
        return id;
    }

    template<class F>
    static void until(F condition, const char* error)
    {
        const auto limit = GetTickCount64() + 8000;
        while (!condition()) {
            require(GetTickCount64() < limit, error);
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
            Sleep(10);
        }
    }

    void send(HWND control, UINT message, WPARAM key = 0) const
    {
        DWORD_PTR value{};
        require(pid && owner(control) == pid && IsWindowVisible(control) && IsWindowEnabled(control) &&
                SendMessageTimeoutW(control, message, key, 0, SMTO_ABORTIFHUNG, 6000, &value),
                "missing or blocked synthetic control");
    }

    HWND button(Item item) const
    {
        require(owner(popup) == pid, "settings panel changed owner");
        auto result = GetDlgItem(popup, int(item));
        if (!result || !IsWindowVisible(result)) return nullptr;
        require(owner(result) == pid && GetParent(result) == popup &&
                GetDlgCtrlID(result) == int(item), "invalid button identity");
        return result;
    }

    void firstPage() const
    {
        for (int i = 0; i < 16; ++i) {
            auto previous = button(Item::Prev);
            if (!previous || !IsWindowEnabled(previous)) break;
            send(previous, BM_CLICK);
        }
    }

    HWND find(Item item) const
    {
        if (auto target = button(item)) return target;
        firstPage();
        for (int i = 0; i < 16; ++i) {
            if (auto target = button(item)) return target;
            auto next = button(Item::Next);
            if (!next || !IsWindowEnabled(next)) break;
            send(next, BM_CLICK);
        }
        throw std::runtime_error("missing setting after page navigation");
    }

    void choose(Item item, bool keyboard = false) const
    {
        if (keyboard) send(find(item), WM_KEYDOWN, VK_RETURN);
        else send(find(item), BM_CLICK);
    }

    bool note(PCWSTR expected) const
    {
        if (owner(popup) != pid || !IsWindowVisible(popup)) return false;
        for (auto control = GetWindow(popup, GW_CHILD); control; control = GetWindow(control, GW_HWNDNEXT)) {
            if (GetDlgCtrlID(control) != int(Item::Note) || !IsWindowVisible(control)) continue;
            wchar_t text[180]{};
            if (GetWindowTextW(control, text, ARRAYSIZE(text)) && wcsstr(text, expected)) return true;
        }
        return false;
    }

    // Attach to an already open, owned control surface without switching pages.
    Integration(HWND controls, DWORD process) : popup(controls), pid(process)
    {
        require(pid && owner(popup) == pid && IsWindowVisible(popup), "unexpected controls owner");
    }

    explicit Integration(HWND panel) : pid(owner(panel))
    {
        send(panel, WM_KEYDOWN, VK_F8);
        until([&] {
            popup = nullptr;
            while ((popup = FindWindowExW(nullptr, popup, L"VitraDesktopControls", nullptr))) {
                if (owner(popup) != pid || !IsWindowVisible(popup)) continue;
                wchar_t title[128]{};
                if (GetWindowTextW(popup, title, ARRAYSIZE(title)) &&
                    std::wstring_view(title).starts_with(L"控制中心")) return true;
            }
            return false;
        }, "F8 did not open control center");
        choose(Item::Integration, true);
        require(note(L"偏好 ") || note(L"系统集成启动中"), "integration page unavailable");
    }

    void close() const
    {
        choose(Item::Back);
        choose(Item::Back);
        require(!IsWindowVisible(popup), "control center did not close");
    }
};

struct ShellFixture {
    const fs::path dir = fs::canonical(fs::current_path()) /
        (L"VitraGuard-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    HWND bar{};
    HANDLE process{};

    explicit ShellFixture(PCWSTR path)
    {
        require(fs::path(path).filename() == L"VitraDockSynthetic.exe" && fs::create_directory(dir),
                "private fixture required");
        try {
            require(SetEnvironmentVariableW(L"VITRA_TEST_DESKTOP", L"1") &&
                    SetEnvironmentVariableW(L"VITRA_TEST_TRAY", L"1") &&
                    SetEnvironmentVariableW(L"VITRA_GUARD_TEMP", dir.c_str()), "test setup");
            auto args = L"\"" + std::wstring(path) + L"\" --vitra-fixture-bar=" +
                        std::to_wstring(GetCurrentProcessId());
            STARTUPINFOW startup{sizeof(startup)};
            PROCESS_INFORMATION child{};
            require(CreateProcessW(path, args.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                                   &startup, &child), "simulated Shell process");
            process = child.hProcess;
            CloseHandle(child.hThread);
            Integration::until([&] {
                require(WaitForSingleObject(process, 0) == WAIT_TIMEOUT, "simulated Shell exited");
                bar = nullptr;
                while ((bar = FindWindowExW(nullptr, bar, L"VitraGuardFixtureBar", nullptr)))
                    if (Integration::owner(bar) == child.dwProcessId && IsWindowVisible(bar) &&
                        GetPropW(bar, L"VitraFixtureWorkspace")) return true;
                return false;
            }, "missing simulated taskbar");
            require(SetEnvironmentVariableW(L"VITRA_GUARD_BAR", std::to_wstring(UINT_PTR(bar)).c_str()),
                    "simulated Shell handle");
        } catch (...) {
            cleanup();
            throw;
        }
    }
    ShellFixture(const ShellFixture&) = delete;
    ShellFixture& operator=(const ShellFixture&) = delete;
    ~ShellFixture() { cleanup(); }

    void cleanup() noexcept
    {
        if (process) {
            if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT) {
                if (bar && Integration::owner(bar) == GetProcessId(process)) PostMessageW(bar, WM_CLOSE, 0, 0);
                if (WaitForSingleObject(process, 3000) == WAIT_TIMEOUT) {
                    TerminateProcess(process, 1);
                    WaitForSingleObject(process, 2000);
                }
            }
            CloseHandle(process);
        }
        SetEnvironmentVariableW(L"VITRA_GUARD_BAR", nullptr);
        SetEnvironmentVariableW(L"VITRA_GUARD_TEMP", nullptr);
        // Never discard an outstanding journal.
        RemoveDirectoryW(dir.c_str());
    }

    UINT_PTR value(PCWSTR property) const { return UINT_PTR(GetPropW(bar, property)); }
    DWORD guardPid() const { return DWORD(value(L"VitraFixtureGuardPid")); }
    bool guarded() const
    {
        auto pid = guardPid();
        if (!pid || value(L"VitraFixtureFlags") != 4 || value(L"VitraFixtureWorkspace") != 2 ||
            IsWindowVisible(bar)) return false;
        auto guard = OpenProcess(SYNCHRONIZE, FALSE, pid);
        if (!guard) return false;
        const auto alive = WaitForSingleObject(guard, 0) == WAIT_TIMEOUT;
        CloseHandle(guard);
        return alive;
    }

    void activate(HWND panel) const
    {
        Integration::until([&] { return GetPropW(panel, L"TestI91Ready") != nullptr; },
                           "synthetic routes not ready for Shell");
        if (guarded()) return;
        Integration controls(panel);
        controls.choose(Integration::Item::Immersive);
        controls.firstPage();
        Integration::until([&] { return guarded() && controls.note(L"守护已就绪"); },
                           "UI did not arm the synthetic Shell guard");
        controls.close();
    }
};
} // namespace desktop_fixture
