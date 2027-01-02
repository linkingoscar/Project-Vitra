// Exercise the assembled Dock -> U -> R -> Rust -> G path across restarts.
// No global input, Shell commands, live capture or replacement profile paths.
#include "host_fixture.h"
#include "desktop_session.h"
#include "../../../native/e15/u/internal.h"
#include "../../../native/e15/r/window.h"
#include <array>

namespace {
using namespace desktop_fixture;
using vitra::e15::u::Item;
using Editor = vitra::e15::r::EditorWindow;
using Ids = std::array<DWORD_PTR, 2>;

struct Desktop : Child {
    Desktop(const wchar_t* path, const Profile& profile) : Child(path, profile, true)
    {
        ready(profile);
        wait([&] { return surface(L"VitraDesktopControls", L"琉境顶栏"); },
             "missing default top bar");
    }

    bool owned(HWND target) const
    {
        DWORD pid{};
        return target && GetWindowThreadProcessId(target, &pid) && pid == process.dwProcessId &&
               WaitForSingleObject(process.hProcess, 0) == WAIT_TIMEOUT;
    }

    HWND surface(PCWSTR type, std::wstring_view prefix) const
    {
        HWND target{};
        while ((target = FindWindowExW(nullptr, target, type, nullptr))) {
            if (!owned(target) || !IsWindowVisible(target)) continue;
            wchar_t text[128]{};
            if (GetWindowTextW(target, text, ARRAYSIZE(text)) &&
                std::wstring_view(text).starts_with(prefix)) return target;
        }
        return nullptr;
    }

    DWORD_PTR send(HWND target, UINT message, WPARAM w = 0, LPARAM l = 0) const
    {
        DWORD_PTR result{};
        require(owned(target) && IsWindowVisible(target) &&
                SendMessageTimeoutW(target, message, w, l, SMTO_ABORTIFHUNG, 3000, &result),
                "owned window lost or unresponsive");
        return result;
    }

    void click(HWND parent, int id, const char* reason) const
    {
        require(owned(parent), "stale command owner");
        const auto button = GetDlgItem(parent, id);
        require(owned(button) && GetParent(button) == parent && IsWindowVisible(button) &&
                IsWindowEnabled(button) && GetDlgCtrlID(button) == id, reason);
        send(parent, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), LPARAM(button));
    }

    HWND center() const
    {
        post(WM_KEYDOWN, VK_F8);
        HWND popup{};
        wait([&] { return (popup = surface(L"VitraDesktopControls", L"控制中心")) != nullptr; },
             "F8 did not open the control center");
        return popup;
    }

    void widgets() const
    {
        require(!visible(L"VitraTimeSurface"), "unexpected widgets on a fresh profile");
        const auto top = surface(L"VitraDesktopControls", L"琉境顶栏");
        click(top, int(Item::Calendar), "top bar calendar unavailable");
        HWND calendar{};
        wait([&] { return (calendar = surface(L"VitraTimeSurface", L"月历 ")) != nullptr; },
             "top bar did not open calendar");
        send(calendar, WM_KEYDOWN, VK_ESCAPE);
        wait([&] { return !visible(L"VitraTimeSurface"); }, "calendar did not dismiss");
        click(center(), int(Item::Widgets), "component center unavailable");
        HWND popup{};
        wait([&] { return (popup = surface(L"VitraDesktopControls", L"组件中心")) != nullptr; },
             "component center did not open");
        click(popup, int(Item::Clock), "add clock unavailable");
        wait([&] { return surface(L"VitraTimeSurface", L"时钟 "); },
             "clock did not draw after AddClock");
        click(popup, int(Item::Month), "add calendar unavailable");
        bothVisible();
    }

    void bothVisible() const
    {
        wait([&] { return surface(L"VitraTimeSurface", L"时钟 ") &&
                         surface(L"VitraTimeSurface", L"月历 "); },
             "clock and calendar not visible together");
        checkSolid(0);
    }

    Ids layout(HWND popup, bool restored) const
    {
        click(popup, int(Item::Editor), "layout editor unavailable");
        HWND editor{};
        wait([&] { return (editor = visible(L"VitraDesktopLayout")) != nullptr; },
             "editor did not open");
        const auto list = GetDlgItem(editor, Editor::List);
        require(send(list, LB_GETCOUNT) == 2, "editor missing widgets or included top bar");
        const Ids ids{send(list, LB_GETITEMDATA, 0), send(list, LB_GETITEMDATA, 1)};
        require(ids[0] && ids[1] && ids[0] != ids[1] &&
                ids[0] != DWORD_PTR(LB_ERR) && ids[1] != DWORD_PTR(LB_ERR),
                "invalid component identifiers");
        const auto remove = GetDlgItem(editor, Editor::Remove);
        const auto apply = GetDlgItem(editor, Editor::Apply);
        require(owned(remove) && owned(apply) && !IsWindowEnabled(apply), "dirty editor at open");
        if (!restored) {
            require(IsWindowEnabled(remove), "new widget already locked");
            click(editor, Editor::Lock, "lock unavailable");
            require(!IsWindowEnabled(remove), "lock did not affect draft");
            click(editor, Editor::Apply, "apply unavailable after lock");
            require(!IsWindowEnabled(apply) && IsWindowEnabled(GetDlgItem(editor, Editor::Undo)),
                    "applied draft did not become undoable");
            click(editor, Editor::Lock, "unlock unavailable");
            require(IsWindowEnabled(remove) && IsWindowEnabled(apply), "unlock did not affect draft");
        } else {
            require(!IsWindowEnabled(remove) && IsWindowEnabled(GetDlgItem(editor, Editor::Lock)),
                    "restart lost committed lock or saved cancelled unlock");
        }
        click(editor, Editor::Cancel, "cancel unavailable");
        wait([&] { return !visible(L"VitraDesktopLayout"); }, "editor did not dismiss");
        bothVisible();
        return ids;
    }
};

void stopReceipt(const wchar_t* path)
{
    require(fs::path(path).filename() == L"VitraDockSynthetic.exe", "expected synthetic host");
    for (auto key : {L"VITRA_TEST_TRAY", L"VITRA_TEST_DESKTOP", L"VITRA_SYNTHETIC_RECOVERY"})
        require(SetEnvironmentVariableW(key, L"1"), "cannot isolate stop test");
    const Profile profile(L"-Stop");
    {
        Desktop app(path, profile);
        app.post(WM_KEYDOWN, VK_F5);
        app.wait([&] { return app.visible(L"VitraDockSurface") && app.value(L"TestFrameReads") &&
                              app.value(L"TestLiveEpoch"); },
                 "missing authorized synthetic frame");
        const auto liveEpoch = app.value(L"TestLiveEpoch");
        const auto panel = app.panel;
        const auto popup = app.center();
        const auto note = [&](PCWSTR expected) {
            if (!IsWindowVisible(popup)) return false;
            for (auto child = GetWindow(popup, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
                if (GetDlgCtrlID(child) != int(Item::Note) || !IsWindowVisible(child)) continue;
                wchar_t text[160]{};
                if (GetWindowTextW(child, text, ARRAYSIZE(text)) && wcsstr(text, expected)) return true;
            }
            return false;
        };
        app.wait([&] { return note(L"本屏玻璃采集会话已开启"); }, "active status missing on the first page");
        require(SetPropW(panel, L"TestHoldRetirement", panel), "cannot gate retirement");
        const auto began = GetTickCount64();
        app.click(popup, int(Item::Stop), "control-center stop unavailable");
        app.wait([&] { return app.value(L"TestRetiring") && !app.visible(L"VitraDockSurface"); },
                 "source did not enter controlled retirement");
        const auto cleared = GetTickCount64() - began;
        require(cleared <= 2000, "old frame not cleared in time");
        const auto reads = app.value(L"TestFrameReads");
        app.send(panel, vitra::DesktopSession::changed, liveEpoch);
        require(app.value(L"TestOldFrameRejected") == liveEpoch, "late notice not rejected");
        require(app.center() == popup, "control center was replaced");
        const auto pending = [&](PCWSTR expected) {
            require(app.value(L"TestRetiring") && !app.visible(L"VitraDockSurface"),
                    "late frame or unexpected release");
            require(!app.caption(L"已停止采集") && !note(L"采集已关闭") && !note(L"采集已停止"),
                    "F02-1: stop reported before worker retirement");
            return note(expected);
        };
        app.wait([&] {
            require(GetTickCount64() - began < 2000, "no visible stopping state before timeout");
            return pending(L"本屏正在停止采集");
        }, "missing stopping state");
        app.wait([&] {
            require(GetTickCount64() - began < 5000, "no visible unconfirmed state during worker hold");
            return pending(L"本屏停采超时 · 未确认");
        }, "missing timeout state");
        const auto timeout = GetTickCount64() - began;
        require(timeout >= 2000, "premature timeout");
        RemovePropW(panel, L"TestHoldRetirement");
        app.wait([&] { return !app.value(L"TestRetiring") && app.caption(L"已停止采集") &&
                             note(L"本屏采集已停止"); }, "worker completion not reflected in control center");
        require(app.value(L"TestConsentRequests") == 1 && app.value(L"TestFrameReads") == reads &&
                !app.visible(L"VitraDockSurface"),
                "reacquired without consent");
        std::printf("F02-1: clear_ms=%llu timeout_notice_ms=%llu stale_rejected=1 no_new_reads=1\n",
                    cleared, timeout);
        app.finish();
    }
    require(dock_fixture::clearProfile(profile.root, profile.tag), "unsafe or incomplete stop cleanup");
    std::puts("F02-1: hidden, stopping, unconfirmed and joined are distinct");
}

void exercise(const wchar_t* path)
{
    require(fs::path(path).filename() == L"VitraDockSynthetic.exe", "expected synthetic host");
    require(SetEnvironmentVariableW(L"VITRA_TEST_TRAY", L"1") &&
            SetEnvironmentVariableW(L"VITRA_TEST_DESKTOP", L"1"), "cannot isolate desktop");
    const Profile profile(L"-Desktop");
    Ids ids{};
    {
        Desktop first(path, profile);
        first.widgets();
        ids = first.layout(first.surface(L"VitraDesktopControls", L"组件中心"), false);
        first.finish();
    }
    require(profile.settled() && fs::file_size(profile.settings / L"desktop.v1") &&
            fs::file_size(profile.settings / L"desktop.v1.bak"), "desktop transaction not settled");
    std::puts("I8 desktop: solid, top bar, F8, component center, clock/calendar, apply and cancel");
    {
        Desktop again(path, profile);
        again.bothVisible();
        require(again.layout(again.center(), true) == ids, "restart changed widget identity or order");
        const auto top = again.surface(L"VitraDesktopControls", L"琉境顶栏");
        again.click(top, int(Item::Center), "top bar control center unavailable");
        HWND popup{};
        again.wait([&] { return (popup = again.surface(L"VitraDesktopControls", L"控制中心")) != nullptr; },
                   "top bar failed to open center");
        again.click(popup, int(Item::Editor), "reopen layout for F4");
        HWND editor{};
        again.wait([&] { return (editor = again.visible(L"VitraDesktopLayout")) != nullptr; }, "missing F4 editor");
        again.send(editor, WM_KEYDOWN, VK_F4);
        again.wait([&] { return !again.visible(L"VitraDesktopLayout") && again.caption(L"已停采 1/1"); },
                   "layout F4 did not reach group stop");
        again.checkSolid(0);
        again.finish();
    }
    require(dock_fixture::clearProfile(profile.root, profile.tag), "unsafe or incomplete profile cleanup");
    std::puts("I8 desktop: restart retained IDs, order and committed lock without capture");
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    if (argc != 2 && !(argc == 3 && std::wstring_view(argv[2]) == L"--stop")) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try {
        if (argc == 3) stopReceipt(argv[1]);
        else exercise(argv[1]);
    } catch (const std::filesystem::filesystem_error& e) {
        std::fprintf(stderr, "I8 desktop: private filesystem error %d\n", e.code().value());
        return 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "I8 desktop: %s\n", e.what());
        return 1;
    }
}
