// Replay Atrium's Explorer callback sequences against Vitra's tray client.
// The message-only window owns a real retry timer but no system tray icon.
#include "tray.h"
#include "shell/tray_protocol.h"

#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using vitra::dock::Tray;
using atrium::tray::HostAction;

void require(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

struct Shell {
    bool add{}, modify{}, v4{true};
    std::vector<DWORD> operations;
    HWND owner{};
    UINT id{}, callback{}, flags{}, version{};
    std::wstring tip;
    bool hasIcon{};
} shell;

bool record(DWORD operation, NOTIFYICONDATAW& info)
{
    shell.operations.push_back(operation);
    shell.owner = info.hWnd;
    shell.id = info.uID;
    if (operation == NIM_SETVERSION) {
        shell.version = info.uVersion;
        return shell.v4;
    }
    if (operation == NIM_DELETE) return true;
    shell.callback = info.uCallbackMessage;
    shell.flags = info.uFlags;
    shell.hasIcon = info.hIcon != nullptr;
    shell.tip = info.szTip;
    return operation == NIM_ADD ? shell.add : operation == NIM_MODIFY && shell.modify;
}

void expect(std::initializer_list<DWORD> operations, const char* message)
{
    require(shell.operations == std::vector<DWORD>(operations), message);
    shell.operations.clear();
}

Tray::Event replay(Tray& tray, UINT version, UINT notification, UINT id = 1)
{
    WPARAM w{};
    LPARAM l{};
    atrium::tray::EncodeCallback(version, id, notification, {-1352, -43}, w, l);
    const auto event = tray.handle(Tray::callback, w, l);
    require(event.has_value(), "tray callback escaped the dispatcher");
    return *event;
}

void sequence(Tray& tray, UINT version, HostAction source, Tray::Action action)
{
    unsigned handled{};
    for (const auto code : atrium::tray::CallbackSequence(source, version)) {
        const auto event = replay(tray, version, code);
        if (event.action == Tray::Action::None) continue;
        require(event.action == action, "incorrect action");
        if (version == 4 && action == Tray::Action::Menu)
            require(event.point.x == -1352 && event.point.y == -43, "negative monitor coordinates lost");
        ++handled;
    }
    require(handled == 1, "dropped or duplicated a user action");
}

void run(HWND owner)
{
    Tray tray(record);
    const auto recreated = RegisterWindowMessageW(L"TaskbarCreated");
    require(recreated != 0, "missing restart event");
    tray.start(owner);
    expect({NIM_ADD, NIM_MODIFY}, "registration did not try existing icon");
    require(replay(tray, 4, NIN_SELECT).action == Tray::Action::None, "inactive icon accepted callbacks");
    require(!tray.handle(WM_TIMER, 42, 0) && !tray.handle(WM_APP + 32, 0, 0),
            "swallowed animation or layout message");
    tray.status(true, false);
    tray.status(true, true);
    expect({}, "registration retried without waiting");

    shell.add = true;
    tray.handle(WM_TIMER, Tray::retryTimer, 0);
    expect({NIM_ADD, NIM_SETVERSION}, "retry did not add and negotiate");
    constexpr UINT flags = NIF_ICON | NIF_TIP | NIF_MESSAGE | NIF_SHOWTIP;
    require(shell.owner == owner && shell.id == 1 && shell.callback == Tray::callback &&
            shell.version == NOTIFYICON_VERSION_4 && shell.hasIcon && (shell.flags & flags) == flags &&
            shell.tip.find(L"磨砂玻璃") != std::wstring::npos, "wrong registration or stale mode");
    tray.handle(WM_TIMER, Tray::retryTimer, 0);
    tray.status(true, true);
    expect({}, "stale timer or unchanged status repeated a Shell call");
    sequence(tray, 4, HostAction::Left, Tray::Action::Focus);
    sequence(tray, 4, HostAction::Right, Tray::Action::Menu);
    require(replay(tray, 4, NIN_KEYSELECT).action == Tray::Action::Focus &&
            replay(tray, 4, NIN_SELECT, 2).action == Tray::Action::None,
            "keyboard activation or foreign ID filter failed");

    shell.modify = true;
    tray.status(true, false);
    tray.status(true, false);
    expect({NIM_MODIFY}, "mode change should modify only once");
    require(shell.tip.find(L"清透玻璃") != std::wstring::npos && !(shell.flags & NIF_ICON),
            "tooltip changed the icon or retained the old mode");
    shell.modify = false;
    tray.status(false, false);
    expect({NIM_MODIFY}, "missed transition to solid");
    shell.add = false;
    shell.modify = true;
    tray.handle(recreated, 0, 0);
    tray.handle(WM_TIMER, Tray::retryTimer, 0);
    expect({NIM_ADD, NIM_MODIFY, NIM_SETVERSION}, "restart recovery or pending retry cancellation failed");
    require(shell.tip.find(L"纯色") != std::wstring::npos, "restored tip claimed capture was active");

    shell.add = true;
    shell.v4 = false;
    tray.handle(recreated, 0, 0);
    expect({NIM_ADD, NIM_SETVERSION}, "restart did not renegotiate");
    sequence(tray, 0, HostAction::Left, Tray::Action::Focus);
    sequence(tray, 0, HostAction::Right, Tray::Action::Menu);
    require(replay(tray, 0, WM_RBUTTONUP, 2).action == Tray::Action::None, "foreign legacy ID accepted");
    tray.stop();
    tray.stop();
    require(!tray.handle(recreated, 0, 0) && !tray.handle(WM_TIMER, Tray::retryTimer, 0),
            "stopped client processed a retry");
    expect({NIM_DELETE}, "shutdown deleted the wrong number of icons");
    shell.add = shell.modify = false;
    tray.start(owner);
    tray.stop();
    require(!tray.handle(WM_TIMER, Tray::retryTimer, 0), "shutdown left an active retry");
    expect({NIM_ADD, NIM_MODIFY}, "removed an icon that was never installed");
}
} // namespace

int main()
{
    const auto owner = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                                       GetModuleHandleW(nullptr), nullptr);
    if (!owner) return 1;
    int result = 0;
    try {
        run(owner);
        std::puts("Dock tray: v4, legacy, keyboard, tooltips, restart, retry and cleanup passed");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Dock tray: %s\n", error.what());
        result = 1;
    }
    DestroyWindow(owner);
    return result;
}
