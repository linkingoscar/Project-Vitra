#ifndef VITRA_GUARD_FIXTURE
#error Only the isolated test taskbar may be observed.
#endif
#include "shell_fixture.h"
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
    auto before = shell.value(L"VitraFixtureWrites");
    auto last = dock.value(L"TestI91Request");
    auto button = ui.find(Item::Immersive);
    require(!IsWindowEnabled(button), "takeover offered with pending recovery");
    // A stale button notification must not reach the coordinator either.
    DWORD_PTR reply{};
    require(SendMessageTimeoutW(ui.popup, WM_COMMAND, MAKEWPARAM(int(Item::Immersive), BN_CLICKED),
                                LPARAM(button), SMTO_ABORTIFHUNG, 2000, &reply) &&
            dock.value(L"TestI91Request") == last && shell.value(L"VitraFixtureWrites") == before &&
            !shell.guardPid(), "disabled command changed the simulated taskbar");
    ui.firstPage();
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
        require(shell.value(L"VitraFixtureWrites") == before && sealed(profile) == coexist,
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
        dock.checkSolid(0);
        dock.finish();
    }
    restored(shell);
    require(profile.settled() && dock_fixture::clearProfile(profile.root, profile.tag), "private cleanup");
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
