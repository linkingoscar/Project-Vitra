// Replay Atrium's Explorer callback sequences against Vitra's tray client.
// The message-only window owns a real retry timer but no system tray icon.
#include "tray.h"
#include "tray_organizer.h"
#include "shell/tray_protocol.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using vitra::dock::Tray;
using vitra::dock::Action;
using vitra::dock::Row;
using vitra::dock::TrayButton;
using vitra::dock::TrayOrganizer;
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
    tray.status(false, false, true);
    tray.status(false, false, true);
    expect({NIM_MODIFY}, "presentation duplicated tray updates");
    tray.handle(recreated, 0, 0);
    expect({NIM_ADD, NIM_SETVERSION}, "presentation lost after shell restart");
    require(shell.tip.find(L"演示模式") != std::wstring::npos, "presentation tip missing after shell restart");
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

// Keep the native test independent of Cargo. Only replay the two fixture
// edits below. The actual Rust ABI tests exercise all Seelen policy branches.
int32_t __cdecl policy(uint32_t* entries, uint32_t count, uint32_t id, uint32_t edit)
{
    if (edit == VG_TRAY_LAYOUT) return id == 0 && count && count <= VG_TRAY_LIMIT;
    if (count == 6 && id == 4 && edit == VG_TRAY_TOGGLE && entries[3] == 4) {
        entries[3] |= VG_TRAY_PROMOTED;
        return 1;
    }
    if (count == 2 && id == 2 && edit == VG_TRAY_UP) {
        std::swap(entries[0], entries[1]);
        return 1;
    }
    return 0;
}

std::atomic_uint scans{}, launches{};
std::atomic_bool unavailable{}, waitForCancel{}, cancelled{};
std::atomic<DWORD> worker{};
std::vector<uint32_t> shortcuts, systemItems;

int32_t __cdecl preferences(uint32_t* rows, const uint64_t* keys, uint32_t count,
                            uint32_t system, uint32_t save)
{
    require(system ? count == 2 && keys[0] == 71 && keys[1] == 92
                   : count == 6 && keys[0] == 1 && keys[5] == 6,
            "preference keys were indexed by the current sort order");
    auto& store = system ? systemItems : shortcuts;
    if (save) store.assign(rows, rows + count);
    else if (store.size() == count) std::copy(store.begin(), store.end(), rows);
    return 1;
}

std::vector<TrayButton> probe(HWND owner, const std::atomic_bool& stop, const TrayButton* selected)
{
    worker = GetCurrentThreadId();
    const TrayButton first{{owner, 1, 2, {7, 8}}, L"Example One", 71};
    const TrayButton second{{owner, 1, 2, {7, 9}}, L"Example Two", 92};
    if (selected) {
        if (!stop && *selected == second) ++launches;
        return {};
    }
    ++scans;
    if (waitForCancel) {
        const auto deadline = GetTickCount64() + 2000;
        while (!stop && GetTickCount64() < deadline) Sleep(1);
        cancelled = stop.load();
    }
    if (unavailable) return {};
    return {first, second};
}

template<class Predicate> void waitFor(Predicate ready, const char* message)
{
    const auto until = GetTickCount64() + 3000;
    while (!ready()) {
        require(GetTickCount64() < until, message);
        Sleep(1);
    }
}

void organize(HWND owner)
{
    vg_register_tray_policy(policy);
    vg_register_tray_preferences(preferences);
    TrayOrganizer tray(probe);
    auto rows = tray.quick();
    const auto choose = [&](const wchar_t* text) {
        auto it = std::find_if(rows.begin(), rows.end(), [=](const auto& item) {
            return item.action == Action::Tray && item.text.find(text) != std::wstring::npos;
        });
        require(it != rows.end(), "missing organizer command");
        const auto command = it->value;
        rows = tray.select(owner, command);
        if (!rows.empty()) tray.beforePopup(rows);
        return command;
    };
    const auto read = [&] {
        choose(L"读取可见系统托盘");
        MSG event{};
        waitFor([&] { return PeekMessageW(&event, owner, TrayOrganizer::ready, TrayOrganizer::ready, PM_REMOVE); },
                "no asynchronous tray response");
        require(tray.complete(event.wParam + 1).empty(), "accepted stale tray response");
        rows = tray.complete(event.wParam);
        require(!rows.empty(), "missing notification fallback");
        tray.beforePopup(rows);
    };
    require(rows.size() >= 3 && rows.front().action == Action::Clear, "missing promoted shortcuts");
    choose(L"展开已折叠");
    require(!rows.empty() && rows.front().action == Action::Focus, "inaccessible folded command");
    choose(L"整理托盘");
    choose(L"聚焦 Dock");
    choose(L"设为优先");
    rows = tray.quick();
    require(rows.size() >= 4 && rows[3].action == Action::Focus && !scans && !launches,
            "promotion failed or shortcuts accessed Explorer");
    auto restored = TrayOrganizer(probe).quick();
    require(restored.size() >= 4 && restored[3].action == Action::Focus && !scans,
            "new tray instance did not restore shortcut promotion");
    rows = tray.select(owner, 0);
    read();
    require(scans == 1 && !launches && worker != GetCurrentThreadId(), "tray read ran on UI thread");
    choose(L"Example Two");
    choose(L"上移");
    require(!rows.empty() && rows.front().text.ends_with(L"Example Two") && !launches &&
            systemItems.size() == 2 && systemItems.front() == (2u | VG_TRAY_PROMOTED),
            "sorting targeted Explorer or lost order");
    choose(L"返回 Vitra");
    read();
    require(rows.front().text.ends_with(L"Example Two"), "refresh forgot session order");
    const auto stale = rows.front().value;
    tray.menuClosed();
    require(tray.select(owner, stale).empty(), "a closed menu retained its system items");
    rows = tray.select(owner, 0);
    read();
    choose(L"Example Two");
    const auto run = choose(L"运行系统托盘项");
    MSG done{};
    waitFor([&] { return PeekMessageW(&done, owner, TrayOrganizer::ready, TrayOrganizer::ready, PM_REMOVE); },
            "no completion for explicit selection");
    require(tray.complete(done.wParam).empty() && launches == 1, "did not invoke exact item once");
    require(tray.select(owner, run).empty(), "accepted stale tray command");
    // This is a synthetic provider. No real shell query, settings or UIA action.
    unavailable = true;
    rows = tray.select(owner, 0);
    read();
    require(rows.front().text.find(L"任务栏设置") != std::wstring::npos && launches == 1,
            "missing settings fallback or replayed invocation");
    choose(L"返回 Vitra");
    waitForCancel = true;
    choose(L"读取可见系统托盘");
    waitFor([] { return scans == 5; }, "cancellable read did not start");
    tray.beforePopup({Row{L"Other menu", Action::Apps}});
    waitFor([] { return cancelled.load(); }, "replacing tray menu did not cancel the query");
    vg_register_tray_preferences(nullptr);
    vg_register_tray_policy(nullptr);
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
        organize(owner);
        std::puts("Dock tray: shortcuts, background provider, order, selection, cancellation and fallback passed");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Dock tray: %s\n", error.what());
        result = 1;
    }
    DestroyWindow(owner);
    return result;
}
