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
using namespace vitra::i9;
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

void run(const wchar_t* mode, DWORD code = 0, ShellManager* owner = nullptr)
{
    const auto path = guard::ownImage();
    std::wstring cmd = L"\"" + path + L"\" " + mode;
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    require(CreateProcessW(path.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                           nullptr, nullptr, &si, &pi) != FALSE, "test role launch failed");
    CloseHandle(pi.hThread);
    guard::Handle child(pi.hProcess);
    waitFor([&] {
        if (owner) owner->tick(true);
        return WaitForSingleObject(child.value, 0) == WAIT_OBJECT_0;
    }, "role timeout");
    DWORD actual{};
    require(GetExitCodeProcess(child.value, &actual) && actual == code, "test role failed");
}

bool shown(HWND bar) { return IsWindowVisible(bar) != FALSE; }
DWORD bits(HWND bar) { return DWORD(UINT_PTR(GetPropW(bar, L"VitraFixtureFlags")) - 1); }
UINT_PTR writes(HWND bar) { return UINT_PTR(GetPropW(bar, L"VitraFixtureWrites")); }
bool workspace(HWND bar, DWORD flags)
{
    return UINT_PTR(GetPropW(bar, L"VitraFixtureWorkspace")) == (flags & 1u) + 1;
}
void setBits(HWND bar, DWORD value)
{
    require(SetPropW(bar, L"VitraFixtureFlags", HANDLE(UINT_PTR(value + 1))) &&
            SetPropW(bar, L"VitraFixtureWorkspace", HANDLE(UINT_PTR((value & 1u) + 1))), "fixture flags");
}

fs::path privateJournal()
{
    wchar_t name[MAX_PATH]{};
    const auto n = GetEnvironmentVariableW(L"VITRA_GUARD_TEMP", name, ARRAYSIZE(name));
    require(n && n < ARRAYSIZE(name) && fs::path(name).is_absolute() &&
            fs::path(name).filename().wstring().starts_with(L"VitraGuard-"), "missing private path");
    return fs::path(name) / (L"shell-restore-" + std::to_wstring(guard::session()) + L".bin");
}

void lostBackup(ShellManager& shell, HWND bar)
{
    const auto path = privateJournal();
    const auto blocker = fs::path(path.wstring() + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp");
    require(fs::remove(path) && !fs::exists(blocker), "cannot simulate journal loss");
    std::ofstream(blocker, std::ios::binary) << "occupied"; // CREATE_NEW must fail.
    require(SetPropW(bar, L"VitraFixtureRejectWrite", HANDLE(UINT_PTR(1))) != FALSE, "write rejection injection");
    shell.tick(true);
    const auto attempt = shell.recovery();
    require(attempt.lease && attempt.failure == RecoveryFailure::Write && !fs::exists(path) &&
            shell.status().issue == ShellIssue::RecoveryPending, "lost backup was acknowledged");
    const auto before = writes(bar);
    for (unsigned i = 0; i < 10; ++i) shell.tick(true);
    require(writes(bar) == before && !shell.select(ShellMode::Coexist) &&
            shell.recovery().lease == attempt.lease && !shell.recovery().settled() && bits(bar) == 3,
            "idle retry or false empty-journal acknowledgement");
    require(fs::remove(blocker) && RemovePropW(bar, L"VitraFixtureRejectWrite"), "cannot repair fixture");
    run(L"--restore-taskbar", 0, &shell);
    require(shell.recovery().lease == attempt.lease && shell.recovery().recovered() &&
            shown(bar) && bits(bar) == 2 && workspace(bar, 2) && !fs::exists(path),
            "independent command missed the dead guard's retained lease");
}

void pendingRestore(ShellManager& shell, HWND owner, HWND bar, std::wstring_view role)
{
    const bool safe = role == L"--safe-mode";
    const auto mode = role == L"--pending-hide" ? ShellMode::Immersive : ShellMode::Coexist;
    require(!shell.start(owner, mode, !safe) && shell.status().issue == ShellIssue::RecoveryPending &&
            shell.status().effective == ShellMode::Unknown && !shell.recovery().settled(),
            "cold launch lost a failed recovery");
    const auto first = shell.recovery();
    if (GetPropW(bar, L"VitraFixtureRejectWrite"))
        require(first.failure == RecoveryFailure::Write && first.lease, "missing write failure");
    else if (GetPropW(bar, L"VitraFixtureFreezeWorkspace"))
        require(first.failure == RecoveryFailure::Readback && first.taskbar == RecoveryReadback::Restored &&
                first.workspace == RecoveryReadback::Unknown, "workspace failure masked by matching flags");
    else require(first.failure == RecoveryFailure::Journal, "missing journal failure");
    shell.tick(false);
    shell.tick(true);
    require(!shell.select(ShellMode::Fusion) && !shell.child() &&
            !shell.select(ShellMode::Coexist) && shell.status().issue == ShellIssue::RecoveryPending &&
            !shell.recovery().settled() && shell.recovery().operation != first.operation,
            "recovery or takeover acknowledged while pending");
    if (role == L"--retry") {
        require(RemovePropW(bar, L"VitraFixtureRejectWrite") &&
                shell.select(ShellMode::Coexist) && shell.recovery().recovered() &&
                shell.recovery().lease == first.lease && shown(bar) && bits(bar) == 2 && workspace(bar, 2),
                "a new process could not retry the original transaction");
        const auto after = writes(bar);
        require(shell.select(ShellMode::Coexist) && shell.recovery().journal == RecoveryJournal::Missing &&
                writes(bar) == after, "repeated menu recovery wrote again");
    }
}

void exercise(std::wstring_view role)
{
    Window owner(L"VitraDockPanel");
    ShellManager shell;
    const HWND bar = guard::primary();
    if (role == L"--cold-user") {
        require(!shell.start(owner.hwnd, ShellMode::Immersive, true) &&
                shell.status().issue == ShellIssue::UserOverride && shell.recovery().relinquished(),
                "cold start failed to surrender an external auto-hide edit");
        shell.tick(false);
        shell.tick(true);
        require(!shell.child() && shown(bar) && bits(bar) == 2 && workspace(bar, 2),
                "cold start rearmed an obsolete preference");
        return;
    }
    if (role == L"--coexist" || role == L"--safe-mode" || role == L"--pending-hide" || role == L"--retry") {
        pendingRestore(shell, owner.hwnd, bar, role);
        return;
    }
    if (role == L"--empty" || role == L"--replacement") {
        const bool replaced = role == L"--replacement";
        require(shell.start(owner.hwnd, ShellMode::Coexist, false) &&
                (replaced ? shell.recovery().relinquished() : shell.recovery().recovered()),
                "wrong empty profile or Explorer replacement outcome");
        const auto before = writes(bar);
        require(shell.select(ShellMode::Coexist) && shell.recovery().journal == RecoveryJournal::Missing &&
                writes(bar) == before, "unexpected duplicate recovery write");
        return;
    }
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
    if (role == L"--unready") {
        const auto before = writes(bar);
        require(!shell.start(bar, ShellMode::Immersive, true) && !shell.child() &&
                shell.status().issue == ShellIssue::MissingGuard && writes(bar) == before,
                "guard opened without a verified owner window");
        return;
    }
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
            bits(bar) == (original | 1u) && workspace(bar, original | 1u) && !shown(bar), "unconfirmed hide");
    if (role == L"--owner-crash") ExitProcess(67); // No owner cleanup.
    if (role == L"--lost-record" || role == L"--guard-lost-record") {
        require(fs::remove(privateJournal()), "lost journal simulation");
    }
    if (role == L"--guard-loss" || role == L"--both" || role == L"--guard-lost-record" || role == L"--lost-write") {
        require(TerminateProcess(shell.child(), 68) &&
                WaitForSingleObject(shell.child(), 2000) == WAIT_OBJECT_0, "guard loss simulation");
        if (role == L"--both") ExitProcess(67);
        if (role == L"--lost-write") return lostBackup(shell, bar);
        shell.tick(true);
        require(!shell.status().guarded && shown(bar) && bits(bar) == original && workspace(bar, original) &&
                shell.recovery().recovered(), "owner failed to roll back");
        const auto prior = shell.recovery();
        require(shell.select(ShellMode::Immersive) && !shown(bar) &&
                shell.select(ShellMode::Coexist) && shell.recovery().recovered() &&
                prior.lease && shell.recovery().lease && shell.recovery().lease != prior.lease,
                "guard restart reused the old lease");
    } else if (role == L"--hang") {
        require(WaitForSingleObject(shell.child(), 5500) == WAIT_OBJECT_0, "guard ignored lost heartbeat");
        shell.tick(true);
        require(!shell.status().guarded && shown(bar) && shell.recovery().recovered() &&
                workspace(bar, original), "guard did not restore during hang");
    } else if (role == L"--late-user") {
        setBits(bar, original);
        shell.tick(false);
        shell.tick(true);
        require(shell.recovery().relinquished() && !shell.status().guarded && shown(bar) &&
                bits(bar) == original && workspace(bar, original), "resume overwrote a last-minute auto-hide edit");
    } else if (role == L"--user") {
        setBits(bar, 0);
        waitFor([&] {
            shell.tick(true);
            return shell.status().issue == ShellIssue::UserOverride;
        }, "guard missed user edit");
        require(shown(bar) && bits(bar) == 0, "user edit overwritten");
        shell.tick(false);
        shell.tick(true);
        require(!shell.status().guarded && shown(bar) && bits(bar) == 0 && workspace(bar, 0) &&
                shell.recovery().relinquished(), "resume overrode user edit");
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
        require(shell.select(ShellMode::Coexist) && shell.recovery().recovered() &&
                shown(bar) && bits(bar) == original && workspace(bar, original), "coexistence");
    }
    shell.stop();
}

void coldRecovery(HWND bar, const fs::path& dir)
{
    const auto path = privateJournal();
    const auto orphan = [&] {
        setBits(bar, 2);
        run(L"--both", 67);
        guard::Snapshot pending{};
        require(!shown(bar) && bits(bar) == 3 && workspace(bar, 3) &&
                guard::Journal{}.read(pending) == guard::Load::Valid, "missing durable undo record");
        return pending;
    };
    const auto repeat = [&] {
        const auto before = writes(bar);
        run(L"--restore-taskbar");
        require(shown(bar) && bits(bar) == 2 && workspace(bar, 2) && fs::is_empty(dir) &&
                writes(bar) == before, "duplicate command wrote again or left an incomplete rollback");
    };
    orphan();
    run(L"--restore-taskbar");
    repeat();
    orphan();
    setBits(bar, 2);
    const auto edited = writes(bar);
    run(L"--cold-user");
    require(writes(bar) == edited + 1, "cold recovery should restore only visibility");
    repeat();

    std::ofstream(path, std::ios::binary) << "broken";
    const auto before = writes(bar);
    for (auto role : {L"--coexist", L"--safe-mode", L"--pending-hide"}) run(role);
    run(L"--restore-taskbar", 1);
    std::string contents;
    std::ifstream(path, std::ios::binary) >> contents;
    require(contents == "broken" && fs::file_size(path) == 6 && writes(bar) == before,
            "corruption changed the journal or the taskbar");
    require(fs::remove(path), "private corrupt fixture cleanup");

    const auto pending = orphan();
    require(SetPropW(bar, L"VitraFixtureRejectWrite", HANDLE(UINT_PTR(1))) != FALSE, "write rejection injection");
    run(L"--safe-mode");
    run(L"--coexist");
    run(L"--restore-taskbar", 1);
    guard::Snapshot stillPending{};
    require(guard::Journal{}.read(stillPending) == guard::Load::Valid && stillPending == pending &&
            shown(bar) && bits(bar) == 3, "write failure lost recovery evidence");
    run(L"--retry");
    repeat();

    orphan();
    require(SetPropW(bar, L"VitraFixtureFreezeWorkspace", HANDLE(UINT_PTR(1))) != FALSE, "workspace injection");
    run(L"--coexist");
    run(L"--restore-taskbar", 1);
    require(fs::exists(path) && bits(bar) == 2 && !workspace(bar, 2), "workspace lag accepted");
    RemovePropW(bar, L"VitraFixtureFreezeWorkspace");
    setBits(bar, 2); // The simulated Shell has finally updated the reservation.
    repeat();

    orphan();
    {
        guard::Handle held(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                       OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        require(bool(held), "could not hold private journal open");
        run(L"--coexist");
        run(L"--restore-taskbar", 1);
        require(fs::exists(path) && bits(bar) == 2 && workspace(bar, 2), "journal retirement failure lost");
    }
    repeat();

    orphan();
    const auto previous = writes(bar);
    run(L"--replacement");
    require(!shown(bar) && writes(bar) == previous && fs::is_empty(dir), "stale HWND was written");
    ShowWindow(bar, SW_SHOWNOACTIVATE);
    setBits(bar, 2);
}

void verify()
{
    const auto dir = fs::temp_directory_path() / (L"VitraGuard-" + std::to_wstring(GetCurrentProcessId()) +
                     L"-" + std::to_wstring(GetTickCount64()));
    Window fixture(guard::primaryClass);
    ShowWindow(fixture.hwnd, SW_SHOWNOACTIVATE);
    require(SetEnvironmentVariableW(L"VITRA_GUARD_TEMP", dir.c_str()) &&
            SetEnvironmentVariableW(L"VITRA_GUARD_BAR", std::to_wstring(UINT_PTR(fixture.hwnd)).c_str()),
            "test configuration");
    require(!fs::exists(dir), "private fixture path already exists");
    run(L"--empty");
    run(L"--restore-taskbar");
    require(!fs::exists(dir) && !writes(fixture.hwnd), "empty startup provisioned a journal or changed the bar");
    require(fs::create_directory(dir), "private directory unavailable");
    run(L"--empty");
    for (const auto role : {L"--normal", L"--owner-crash", L"--guard-loss", L"--hang", L"--user",
                            L"--emergency", L"--lost-record", L"--guard-lost-record", L"--preflight",
                            L"--late-user", L"--unready", L"--lost-write", L"--partial"}) {
        const DWORD original = !wcscmp(role, L"--normal") ? 3u : 2u;
        setBits(fixture.hwnd, original);
        run(role, !wcscmp(role, L"--owner-crash") ? 67 : 0);
        waitFor([&] {
            guard::Handle lease(OpenMutexW(SYNCHRONIZE, FALSE, guard::leaseName));
            const DWORD expected = !wcscmp(role, L"--user") ? 0u :
                                   !wcscmp(role, L"--preflight") ? (original | 1u) : original;
            return !lease && shown(fixture.hwnd) && bits(fixture.hwnd) == expected &&
                   workspace(fixture.hwnd, expected) && fs::is_empty(dir);
        }, "guard left a hidden bar, settings, lease or journal");
    }
    for (unsigned replay = 1; replay < 10; ++replay) {
        run(L"--owner-crash", 67);
        waitFor([&] {
            guard::Handle lease(OpenMutexW(SYNCHRONIZE, FALSE, guard::leaseName));
            return !lease && shown(fixture.hwnd) && bits(fixture.hwnd) == 2 &&
                   workspace(fixture.hwnd, 2) && fs::is_empty(dir);
        }, "owner interruption did not leave the simulated Shell clean");
    }
    coldRecovery(fixture.hwnd, dir);
    require(fs::remove(dir), "fixture cleanup");
    std::puts("I9.0 F02-5/6: safe/coexist/menu/independent recovery, corrupt and missing records, write and "
              "workspace failures, retirement, Explorer replacement, nested tray, 10 owner crashes, "
              "guard restart, hang, external edit, preflight race and partial rollback passed");
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    try {
        if (argc == 2 && std::wstring_view(argv[1]) == L"--replacement") {
            // A different process owns the new simulated Explorer. Its own
            // settings and all of the old owner's handles must be left alone.
            Window replacement(guard::primaryClass);
            ShowWindow(replacement.hwnd, SW_SHOWNOACTIVATE);
            setBits(replacement.hwnd, 3);
            require(SetEnvironmentVariableW(L"VITRA_GUARD_BAR", std::to_wstring(UINT_PTR(replacement.hwnd)).c_str()) &&
                    vg_guard_entry(plan) == -1, "replacement startup");
            exercise(argv[1]);
            require(shown(replacement.hwnd) && bits(replacement.hwnd) == 3 &&
                    workspace(replacement.hwnd, 3) && !writes(replacement.hwnd), "old lease touched new Explorer");
            return 0;
        }
        const auto exit = vg_guard_entry(plan);
        if (exit != -1) return exit;
        if (argc == 1) verify();
        else exercise(argv[1]);
        return 0;
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "I9.0 guard failed: %s\n", ex.what());
        return 1;
    }
}
