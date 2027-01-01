#ifndef VITRA_GUARD_FIXTURE
#error This test must never link the production taskbar port.
#endif
#include "e15/i/shell_manager.h"
#include "e15/i/guard_journal.h"
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string_view>

namespace {
using namespace vitra::e15;
namespace fs = std::filesystem;

void require(bool ok, const char* reason)
{
    if (!ok) throw std::runtime_error(reason);
}

int32_t __cdecl plan(uint32_t mode, uint32_t bits, uint32_t visible)
{
    if (!visible || bits > 3) return -1;
    if (mode == uint32_t(ShellMode::Immersive)) return int(bits | 1);
    if (mode == uint32_t(ShellMode::Fusion)) return int(bits | 5);
    return -1;
}

struct Window {
    HWND hwnd{};
    explicit Window(const wchar_t* name)
    {
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = DefWindowProcW;
        wc.lpszClassName = name;
        require(RegisterClassW(&wc) != 0, "cannot register owned window");
        hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, name, L"", WS_POPUP,
                               0, 0, 32, 12, nullptr, nullptr, wc.hInstance, nullptr);
        require(hwnd != nullptr, "cannot create owned window");
    }
    ~Window() { DestroyWindow(hwnd); }
};

void pump()
{
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
}

template<class Predicate>
void waitFor(Predicate satisfied, const char* reason)
{
    const auto until = GetTickCount64() + 7000;
    for (;;) {
        pump();
        if (satisfied()) return;
        require(GetTickCount64() < until, reason);
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
    }
}

void run(const wchar_t* mode, DWORD code = 0)
{
    const auto path = guard::ownImage();
    std::wstring cmd = L"\"" + path + L"\" " + mode;
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    require(CreateProcessW(path.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                           nullptr, nullptr, &si, &pi) != FALSE, "test role launch failed");
    CloseHandle(pi.hThread);
    guard::Handle child(pi.hProcess);
    waitFor([&] { return WaitForSingleObject(child.value, 0) == WAIT_OBJECT_0; }, "role timeout");
    DWORD actual{};
    require(GetExitCodeProcess(child.value, &actual) && actual == code, "test role failed");
}

bool shown(HWND bar) { return IsWindowVisible(bar) != FALSE; }
DWORD bits(HWND bar) { return DWORD(UINT_PTR(GetPropW(bar, L"VitraFixtureFlags")) - 1); }
void setBits(HWND bar, DWORD value)
{
    require(SetPropW(bar, L"VitraFixtureFlags", HANDLE(UINT_PTR(value + 1))) != FALSE, "fixture flags");
}

void exercise(std::wstring_view role)
{
    Window owner(L"VitraDockPanel");
    ShellManager shell;
    const HWND bar = guard::primary();
    if (role == L"--contender") {
        require(!shell.start(owner.hwnd, ShellMode::Immersive, true) &&
                shell.status().issue == ShellIssue::UnknownOwner && !shown(bar), "lease stolen");
        require(!shell.select(ShellMode::Coexist) &&
                shell.status().issue == ShellIssue::RecoveryPending && !shown(bar),
                "second instance acknowledged or changed the first owner's state");
        return;
    }
    require(bar && shown(bar), "test bar missing");
    const auto original = bits(bar);
    if (role == L"--partial") {
        require(SetPropW(bar, L"VitraFixturePreHideChange", HANDLE(UINT_PTR(1))) != FALSE, "test injection");
        require(!shell.start(owner.hwnd, ShellMode::Immersive, true), "partial takeover accepted");
        RemovePropW(bar, L"VitraFixturePreHideChange");
        shell.stop();
        require(!shown(bar) && bits(bar) == original, "partial rollback touched an unowned field");
        guard::Snapshot fake{};
        require(guard::collect(fake) && guard::visible(fake, 0, true), "reset owned fixture");
        return;
    }
    if (role == L"--preflight") {
        require(SetPropW(bar, L"VitraFixturePreflightChange", HANDLE(UINT_PTR(1))) != FALSE, "test injection");
        require(!shell.start(owner.hwnd, ShellMode::Immersive, true), "raced takeover accepted");
        RemovePropW(bar, L"VitraFixturePreflightChange");
        shell.stop();
        require(shown(bar) && bits(bar) == (original | 1u), "preflight reverted an external edit");
        return;
    }
    require(shell.start(owner.hwnd, ShellMode::Immersive, true), "guard handshake or immersion failed");
    require(shell.status().guarded && shell.status().effective == ShellMode::Immersive &&
            bits(bar) == (original | 1u) && !shown(bar), "unconfirmed hide");
    if (role == L"--owner-crash") ExitProcess(67); // No owner cleanup.
    if (role == L"--lost-record" || role == L"--guard-lost-record") {
        wchar_t name[MAX_PATH]{};
        const auto n = GetEnvironmentVariableW(L"VITRA_GUARD_TEMP", name, ARRAYSIZE(name));
        require(n && n < ARRAYSIZE(name) && fs::path(name).filename().wstring().starts_with(L"VitraGuard-"),
                "missing private path");
        require(fs::remove(fs::path(name) / (L"shell-restore-" + std::to_wstring(guard::session()) + L".bin")),
                "lost journal simulation");
    }
    if (role == L"--guard-loss" || role == L"--both" || role == L"--guard-lost-record") {
        require(TerminateProcess(shell.child(), 68) &&
                WaitForSingleObject(shell.child(), 2000) == WAIT_OBJECT_0, "guard loss simulation");
        if (role == L"--both") ExitProcess(67);
        shell.tick(true);
        require(!shell.status().guarded && shown(bar) && bits(bar) == original, "owner failed to roll back");
    } else if (role == L"--hang") {
        require(WaitForSingleObject(shell.child(), 5500) == WAIT_OBJECT_0, "guard ignored lost heartbeat");
        shell.tick(true);
        require(!shell.status().guarded && shown(bar), "guard did not restore during hang");
    } else if (role == L"--user") {
        setBits(bar, 0);
        waitFor([&] {
            shell.tick(true);
            return shell.status().issue == ShellIssue::UserOverride;
        }, "guard missed user edit");
        require(shown(bar) && bits(bar) == 0, "user edit overwritten");
        shell.tick(false);
        shell.tick(true);
        require(!shell.status().guarded && shown(bar) && bits(bar) == 0, "resume overrode user edit");
    } else if (role == L"--emergency" || role == L"--lost-record") {
        run(L"--restore-taskbar");
        waitFor([&] {
            shell.tick(true);
            return !shell.status().guarded && shown(bar);
        }, "independent recovery failed");
    } else {
        run(L"--contender");
        require(shell.reveal(3) && !shell.reveal(3) && shell.reveal(4) &&
                shown(bar) && bits(bar) == (original & ~1u), "temporary reveal");
        shell.release(3);
        shell.tick(true);
        require(shown(bar) && shell.status().reveals == 1, "nested release");
        shell.release(4);
        require(shown(bar), "callback hid taskbar synchronously");
        shell.tick(true);
        require(!shown(bar), "last popup did not re-arm");
        require(shell.reveal(5) && shell.select(ShellMode::Fusion) && shown(bar) &&
                bits(bar) == (original & ~1u), "mode transition during popup");
        shell.release(5);
        shell.tick(true);
        require(shown(bar) && bits(bar) == (original | 1u), "fusion");
        require(shell.select(ShellMode::Coexist) && shown(bar) && bits(bar) == original, "coexistence");
    }
    shell.stop();
}

void verify()
{
    const auto dir = fs::temp_directory_path() / (L"VitraGuard-" + std::to_wstring(GetCurrentProcessId()) +
                     L"-" + std::to_wstring(GetTickCount64()));
    require(fs::create_directory(dir), "private directory unavailable");
    Window fixture(guard::primaryClass);
    ShowWindow(fixture.hwnd, SW_SHOWNOACTIVATE);
    require(SetEnvironmentVariableW(L"VITRA_GUARD_TEMP", dir.c_str()) &&
            SetEnvironmentVariableW(L"VITRA_GUARD_BAR", std::to_wstring(UINT_PTR(fixture.hwnd)).c_str()),
            "test configuration");
    for (const auto role : {L"--normal", L"--owner-crash", L"--guard-loss", L"--hang", L"--user",
                            L"--emergency", L"--lost-record", L"--guard-lost-record", L"--preflight",
                            L"--partial"}) {
        const DWORD original = !wcscmp(role, L"--normal") ? 3u : 2u;
        setBits(fixture.hwnd, original);
        run(role, !wcscmp(role, L"--owner-crash") ? 67 : 0);
        waitFor([&] {
            guard::Handle lease(OpenMutexW(SYNCHRONIZE, FALSE, guard::leaseName));
            const DWORD expected = !wcscmp(role, L"--user") ? 0u :
                                   !wcscmp(role, L"--preflight") ? (original | 1u) : original;
            return !lease && shown(fixture.hwnd) && bits(fixture.hwnd) == expected && fs::is_empty(dir);
        }, "guard left a hidden bar, settings, lease or journal");
    }
    setBits(fixture.hwnd, 2);
    run(L"--both", 67);
    require(!shown(fixture.hwnd) && !fs::is_empty(dir), "missing durable undo record");
    run(L"--restore-taskbar");
    require(shown(fixture.hwnd) && bits(fixture.hwnd) == 2 && fs::is_empty(dir), "cold recovery failed");
    const auto corrupt = dir / (L"shell-restore-" + std::to_wstring(guard::session()) + L".bin");
    std::ofstream(corrupt, std::ios::binary) << "broken";
    run(L"--restore-taskbar", 1);
    require(shown(fixture.hwnd) && bits(fixture.hwnd) == 2 && fs::file_size(corrupt) == 6,
            "corrupt record accepted");
    require(fs::remove(corrupt) && fs::remove(dir), "fixture cleanup");
    std::puts("I8 owned taskbar: immersive/fusion, nested tray, lease, owner crash, guard loss, hang, external edit, preflight race, partial rollback, lost record, emergency, cold recovery and corrupt record passed");
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    try {
        const auto exit = vg_guard_entry(plan);
        if (exit != -1) return exit;
        if (argc == 1) verify();
        else exercise(argv[1]);
        return 0;
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "I8 guard failed: %s\n", ex.what());
        return 1;
    }
}
