#ifndef VITRA_GUARD_FIXTURE
#error Only the isolated test taskbar may be observed.
#endif
#include "shell_fixture.h"
#include "dock/tray.h"
#include "e15/i/guard_journal.h"
#include <fstream>
#include <iterator>

namespace {
using namespace desktop_fixture;
using vitra::e15::Action;
using vitra::e15::Result;
using vitra::i9::PreferenceWrite;
using vitra::i9::RecoveryFailure;
using Item = Integration::Item;
namespace guard = vitra::e15::guard;

std::string sealed(const Profile& profile)
{
    std::ifstream in(profile.settings / L"desktop.v1", std::ios::binary);
    std::string bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    require(!bytes.empty() && !in.bad(), "missing sealed layout");
    return bytes;
}

guard::Snapshot pending(const ShellFixture& shell)
{
    guard::Snapshot s{};
    require(guard::Journal{}.read(s) == guard::Load::Valid && s.generation && s.count == 1 &&
            s.bars[0].hwnd == shell.bar && s.pid == Integration::owner(shell.bar) &&
            s.autoArmed && s.original == 2 && s.target == 3, "invalid guard generation or target");
    return s;
}

void restored(const ShellFixture& shell)
{
    require(!shell.guardPid() && fs::is_empty(shell.dir) && IsWindowVisible(shell.bar) &&
            shell.value(L"VitraFixtureFlags") == 3 && shell.value(L"VitraFixtureWorkspace") == 1,
            "recovery left a guard, journal, hidden bar or wrong workspace");
}

void invoke(const Child& dock, const Integration& ui, Item item, Result result, bool keyboard = false)
{
    auto request = dock.value(L"TestI91Request");
    const auto action = item == Item::Restore ? Action::RestoreWindows :
                        item == Item::Fusion ? Action::SelectFusion : Action::SelectImmersive;
    ui.choose(item, keyboard);
    ui.firstPage();
    require(dock.value(L"TestI91Request") > request && dock.value(L"TestI91Action") == UINT_PTR(action) &&
            dock.value(L"TestI91Screen") == 0x6101 && dock.value(L"TestI91Topology") > 0 &&
            dock.value(L"TestI91Revision") > 1 && dock.value(L"TestI91Result") == UINT_PTR(result),
            "UI action missed the intended desktop route, revision or result");
}

void blocked(const Child& dock, const Integration& ui, const ShellFixture& shell)
{
    Integration::until([&] { return ui.note(L"实际 未确认") && ui.note(L"上次恢复未完成"); },
                       "pending recovery not visible");
    // The status row is updated before the existing command buttons. Let
    // the owner finish that same UI dispatch before inspecting enablement.
    ui.send(ui.popup, WM_NULL);
    auto before = shell.value(L"VitraFixtureWrites");
    auto last = dock.value(L"TestI91Request");
    auto button = ui.find(Item::Immersive);
    require(ui.button(Item::Immersive) == button && !IsWindowEnabled(button),
            "takeover offered with pending recovery");
    // A stale button notification must not reach the coordinator either.
    DWORD_PTR reply{};
    require(SendMessageTimeoutW(ui.popup, WM_COMMAND, MAKEWPARAM(int(Item::Immersive), BN_CLICKED),
                                LPARAM(button), SMTO_ABORTIFHUNG, 2000, &reply) &&
            dock.value(L"TestI91Request") == last && shell.value(L"VitraFixtureWrites") == before &&
            !shell.guardPid(), "disabled command changed the simulated taskbar");
    ui.firstPage();
}

void loseTray(const Child& dock, const Integration& ui, const ShellFixture& shell, PCWSTR issue)
{
    // Target only our child. Never send a Shell broadcast.
    const auto restart = RegisterWindowMessageW(L"TaskbarCreated");
    const auto version = dock.value(L"TestTrayVersion");
    require(restart && version && dock.value(L"TestI91Ready") && shell.guardPid() &&
            Integration::owner(dock.panel) == dock.process.dwProcessId &&
            SetPropW(dock.panel, L"TestI91RejectTrayVersion", dock.panel), "tray fault not armed");
    ui.send(dock.panel, restart);
    dock.wait([&] {
        return !dock.value(L"TestI91Ready") && !shell.guardPid() && ui.note(L"偏好 融合") &&
               ui.note(L"实际 共存") && ui.note(L"守护未就绪") && ui.note(issue);
    }, "lost tray entry did not disarm takeover");
    require(dock.value(L"TestTrayVersion") == version && fs::is_empty(shell.dir) &&
            IsWindowVisible(shell.bar) && shell.value(L"VitraFixtureWorkspace") == 1 &&
            RemovePropW(dock.panel, L"TestI91RejectTrayVersion"), "tray loss left an active lease");
    // Drive the scheduled retry as in dock.tray. WM_TIMER is low priority
    // on a busy UI queue. A stale tick is ignored if the real timer won.
    ui.send(dock.panel, WM_TIMER, vitra::dock::Tray::retryTimer);
    require(dock.value(L"TestTrayVersion") > version, "retry did not negotiate a new tray version");
    dock.wait([&] { return dock.value(L"TestI91Ready") != 0; },
              "tray version recovered but desktop readiness did not");
}

void trayAndUserEdit(const Child& dock, const Integration& ui, const ShellFixture& shell, const Profile& profile)
{
    invoke(dock, ui, Item::Fusion, Result::Accepted);
    dock.wait([&] { return ui.note(L"实际 融合") && ui.note(L"守护已就绪"); }, "fusion not armed");
    const auto first = pending(shell);
    const auto preference = sealed(profile);
    loseTray(dock, ui, shell, L"部分屏幕未就绪");
    dock.wait([&] { return ui.note(L"实际 融合") && ui.note(L"守护已就绪"); }, "fusion not rearmed");
    const auto second = pending(shell);
    require(!first.hide && !second.hide && first.generation != second.generation &&
            shell.value(L"VitraFixtureFlags") == 4 && shell.value(L"VitraFixtureWorkspace") == 2 &&
            sealed(profile) == preference, "tray retry reused stale ownership or changed preference");

    // The simulated user cleared both bits. The port stores bits + 1.
    // Publish the matching work area before the guard can observe the edit.
    const auto writes = shell.value(L"VitraFixtureWrites");
    require(Integration::owner(shell.bar) == GetProcessId(shell.process) &&
            SetPropW(shell.bar, L"VitraFixtureWorkspace", HANDLE(UINT_PTR(1))) &&
            SetPropW(shell.bar, L"VitraFixtureFlags", HANDLE(UINT_PTR(1))), "user edit injection");
    dock.wait([&] { return ui.note(L"实际 共存") && ui.note(L"琉境已让出控制"); }, "user edit missed");
    loseTray(dock, ui, shell, L"琉境已让出控制");
    require(!shell.guardPid() && ui.note(L"实际 共存") && ui.note(L"琉境已让出控制") &&
            dock.value(L"TestI91YieldedLease") == second.generation &&
            sealed(profile) == preference, "tray retry overrode the user edit");
    // The guard already retired this lease. A subsequent explicit restore
    // probes the journal again and must not reuse a previous receipt.
    invoke(dock, ui, Item::Restore, Result::Accepted, true);
    dock.wait([&] { return ui.note(L"偏好 共存") && ui.note(L"无待恢复项，保留当前设置"); },
              "no-op restore claimed a system change");
    require(!dock.value(L"TestI91Lease") &&
            shell.value(L"VitraFixtureWrites") == writes, "restore rewrote the external edit");
}

void exercise(PCWSTR path)
{
    require(SetEnvironmentVariableW(L"VITRA_TEST_DISPLAY_PAIR", nullptr), "single display fixture");
    const ShellFixture shell(path);
    const Profile profile(L"-I91");
    guard::Snapshot transaction{};
    std::string original, coexist;
    {
        Child dock(path, profile, true);
        dock.ready(profile);
        shell.activate(dock.panel);
        const Integration ui(dock.panel);
        require(ui.note(L"实际 沉浸") && ui.note(L"守护已就绪"), "missing guarded state");
        transaction = pending(shell);
        original = sealed(profile);
        const auto writes = shell.value(L"VitraFixtureWrites");
        require(SetPropW(shell.bar, L"VitraFixtureRejectWrite", shell.bar), "cannot inject rejected write");
        invoke(dock, ui, Item::Restore, Result::Failed, true);
        blocked(dock, ui, shell);
        require(ui.note(L"恢复未确认") && dock.value(L"TestI91Lease") == transaction.generation &&
                dock.value(L"TestI91Failure") == UINT_PTR(RecoveryFailure::Write) + 1 &&
                shell.value(L"VitraFixtureWrites") > writes && shell.value(L"VitraFixtureFlags") == 4 &&
                pending(shell) == transaction && sealed(profile) == original, "rejected write lost its evidence");
        dock.finish();
    }
    {
        Child dock(path, profile, true);
        dock.ready(profile);
        const Integration ui(dock.panel);
        blocked(dock, ui, shell);
        require(pending(shell) == transaction && sealed(profile) == original &&
                RemovePropW(shell.bar, L"VitraFixtureRejectWrite"), "restart lost pending ownership");
        invoke(dock, ui, Item::Restore, Result::Accepted);
        Integration::until([&] { return ui.note(L"已恢复 Windows 任务栏") && ui.note(L"实际 共存"); },
                           "UI missed the verified recovery");
        restored(shell);
        coexist = sealed(profile);
        require(coexist != original && dock.value(L"TestI91Lease") == transaction.generation &&
                dock.value(L"TestI91Preference") == UINT_PTR(PreferenceWrite::Saved) + 1,
                "recovery did not persist against the original generation");
        const auto before = shell.value(L"VitraFixtureWrites");
        invoke(dock, ui, Item::Restore, Result::Accepted, true);
        dock.wait([&] { return ui.note(L"无待恢复项，保留当前设置"); }, "duplicate reported a new restore");
        require(!dock.value(L"TestI91Lease") && shell.value(L"VitraFixtureWrites") == before && sealed(profile) == coexist,
                "duplicate recovery mutated settings");
        dock.finish();
    }
    std::puts("I9.1 R5: F8 -> integration -> Rust plan + guard -> rejected write -> pending UI -> restart "
              "-> same lease restored -> readback and preference saved -> duplicate no-op");
    {
        Child dock(path, profile, true);
        dock.ready(profile);
        const Integration ui(dock.panel);
        require(ui.note(L"偏好 共存") && ui.note(L"实际 共存") && sealed(profile) == coexist,
                "restart did not read the committed preference");
        restored(shell);
        auto lock = profile.settings / L"desktop.v1.lock";
        {
            guard::Handle held(CreateFileW(lock.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                                            FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            const auto before = shell.value(L"VitraFixtureWrites");
            require(bool(held), "cannot hold private writer lock");
            invoke(dock, ui, Item::Immersive, Result::Failed);
            require(shell.value(L"VitraFixtureWrites") == before && sealed(profile) == coexist,
                    "failed preference save reached the taskbar");
            restored(shell);
        }
        invoke(dock, ui, Item::Fusion, Result::Accepted, true);
        Integration::until([&] { return ui.note(L"实际 融合") && ui.note(L"守护已就绪"); }, "fusion missing");
        const auto fusion = pending(shell);
        require(!fusion.hide && fusion.generation != transaction.generation &&
                SetPropW(shell.bar, L"VitraFixtureFreezeWorkspace", shell.bar), "cannot freeze workspace");
        invoke(dock, ui, Item::Restore, Result::Failed);
        blocked(dock, ui, shell);
        require(dock.value(L"TestI91Failure") == UINT_PTR(RecoveryFailure::Readback) + 1 &&
                pending(shell) == fusion && shell.value(L"VitraFixtureFlags") == 3 &&
                shell.value(L"VitraFixtureWorkspace") == 2, "matching flags masked stale workspace");
        require(RemovePropW(shell.bar, L"VitraFixtureFreezeWorkspace") &&
                SetPropW(shell.bar, L"VitraFixtureWorkspace", HANDLE(UINT_PTR(1))), "workspace receipt");
        {
            const auto unsaved = sealed(profile);
            guard::Handle held(CreateFileW(lock.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                                            FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            require(bool(held), "cannot block preference write");
            invoke(dock, ui, Item::Restore, Result::Accepted);
            Integration::until([&] { return ui.note(L"实际 共存") && ui.note(L"共存偏好未保存"); },
                               "verified system recovery masked failed preference write");
            restored(shell);
            require(dock.value(L"TestI91Preference") == UINT_PTR(PreferenceWrite::Failed) + 1 &&
                    sealed(profile) == unsaved, "write failure was not recoverable");
        }
        invoke(dock, ui, Item::Restore, Result::Accepted);
        Integration::until([&] { return ui.note(L"偏好 共存") && ui.note(L"实际 共存") &&
                                       !ui.note(L"共存偏好未保存"); }, "preference retry not confirmed");
        coexist = sealed(profile);
        dock.checkSolid(0);
        dock.finish();
    }
    {
        Child dock(path, profile, true);
        dock.ready(profile);
        const Integration ui(dock.panel);
        require(ui.note(L"偏好 共存") && ui.note(L"实际 共存") && sealed(profile) == coexist,
                "retry did not survive restart");
        restored(shell);
        trayAndUserEdit(dock, ui, shell, profile);
        dock.checkSolid(0);
        dock.finish();
    }
    require(!shell.guardPid() && fs::is_empty(shell.dir) && IsWindowVisible(shell.bar) &&
            shell.value(L"VitraFixtureFlags") == 1 && shell.value(L"VitraFixtureWorkspace") == 1,
            "shutdown did not preserve the user taskbar and workspace");
    require(profile.settled() && dock_fixture::clearProfile(profile.root, profile.tag), "private cleanup");
    std::puts("I9.1 F02-4/6: tray version rejected -> guard exits -> verified retry with new lease; "
              "user edit -> relinquished -> tray retry and restore preserve external flags");
    std::puts("I9.1 R5/C13: blocked save -> no system write; fusion -> stale workspace -> pending UI "
              "-> readback repaired, preference blocked -> retry -> restart in coexistence, no capture");
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    if (argc != 2) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try { exercise(argv[1]); }
    catch (const std::filesystem::filesystem_error& e) {
        std::fprintf(stderr, "I9.1 recovery: private file error %d\n", e.code().value());
        return 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "I9.1 recovery: %s\n", e.what());
        return 1;
    }
    return 0;
}
