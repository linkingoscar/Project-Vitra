// Replay Atrium's Explorer callback sequences against Vitra's tray client.
// The message-only window owns a real retry timer but no system tray icon.
#include "tray.h"
#include "tray_organizer.h"
#include "reliability/tray_resolution.h"
#include "shell/tray_protocol.h"
#include "visuals.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using vitra::dock::Tray;
using vitra::dock::Action;
using vitra::dock::Menu;
using vitra::dock::Row;
using vitra::dock::TrayButton;
using vitra::dock::TrayOrganizer;
using vitra::dock::TrayResult;
using vitra::dock::TrayStatus;
namespace targets = vitra::dock::tray_resolution;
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
    require(!tray.ready(), "failed registration certified the taskbar entry");
    require(replay(tray, 4, NIN_SELECT).action == Tray::Action::None, "inactive icon accepted callbacks");
    require(!tray.handle(WM_TIMER, 42, 0) && !tray.handle(WM_APP + 32, 0, 0),
            "swallowed animation or layout message");
    tray.status(true, false);
    tray.status(true, true);
    expect({}, "registration retried without waiting");

    shell.add = true;
    tray.handle(WM_TIMER, Tray::retryTimer, 0);
    expect({NIM_ADD, NIM_SETVERSION}, "retry did not add and negotiate");
    require(tray.ready(), "successful retry stayed disarmed");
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
    require(!tray.ready() && replay(tray, 4, NIN_SELECT).action == Tray::Action::None,
            "failed tooltip update retained readiness or stale callbacks");
    shell.add = false;
    tray.handle(WM_TIMER, Tray::retryTimer, 0);
    expect({NIM_ADD, NIM_MODIFY}, "retry did not verify the failed icon");
    require(!tray.ready(), "failed re-registration certified a stale icon");
    shell.modify = true;
    tray.handle(recreated, 0, 0);
    tray.handle(WM_TIMER, Tray::retryTimer, 0);
    expect({NIM_ADD, NIM_MODIFY, NIM_SETVERSION}, "restart recovery or pending retry cancellation failed");
    require(tray.ready() && shell.tip.find(L"纯色") != std::wstring::npos,
            "restored entry missing or claimed capture was active");

    shell.add = true;
    shell.v4 = false;
    tray.handle(recreated, 0, 0);
    expect({NIM_ADD, NIM_SETVERSION}, "restart did not renegotiate");
    require(!tray.ready(), "legacy callbacks certified as v4");
    sequence(tray, 0, HostAction::Left, Tray::Action::Focus);
    sequence(tray, 0, HostAction::Right, Tray::Action::Menu);
    require(replay(tray, 0, WM_RBUTTONUP, 2).action == Tray::Action::None, "foreign legacy ID accepted");
    shell.v4 = true;
    tray.handle(WM_TIMER, Tray::retryTimer, 0);
    expect({NIM_ADD, NIM_SETVERSION}, "legacy registration never retried v4");
    require(tray.ready(), "v4 retry not confirmed");
    shell.modify = false;
    tray.groupStatus(L"等待停采");
    expect({NIM_MODIFY}, "missing group update");
    require(!tray.ready(), "failed group update retained readiness");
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

// Synthetic provider only. Exercise the production resolver, including
// changed shell evidence between reading the menu and requesting an action.
TrayResult snapshot;
std::atomic_uint actions{}, requests{};
std::atomic_bool holdRead{}, sawCancel{};
std::atomic<DWORD> reading{};
TrayResult query(HWND, const std::atomic_bool& stop, const TrayButton* selected)
{
    ++requests;
    if (stop) return {TrayStatus::Cancelled};
    if (!selected && holdRead) {
        reading = GetCurrentThreadId();
        const auto deadline = GetTickCount64() + 5000;
        while (!stop && GetTickCount64() < deadline) Sleep(1);
        sawCancel = stop.load();
        return snapshot; // A slow provider may still return a usable-looking result.
    }
    if (!selected) return snapshot;
    if (snapshot.status != TrayStatus::Ready) return {snapshot.status};
    if (snapshot.items.empty()) return {TrayStatus::Stale};
    const auto match = targets::Scan(snapshot.items).resolve(*selected, snapshot.items.front().key);
    if (match.status != TrayStatus::Ready) return {match.status};
    if (!stop && snapshot.items.at(match.index) == *selected) ++actions;
    return {TrayStatus::Invoked};
}

void reliability(HWND owner)
{
    vg_register_tray_policy(policy);
    const TrayButton first{{owner, 91, 1ull << 40, {1, 2}}, L"同名项", 12};
    auto second = first;
    second.key.runtime.back()++;
    auto invalid = first;
    invalid.key.runtime.clear();
    auto conflict = first;
    conflict.label = L"冲突项";
    auto restarted = first;
    ++restarted.key.started;
    auto changed = first;
    ++changed.preference;
    const std::vector<TrayButton> fresh{second, first};
    const targets::Scan scan(fresh);
    require(scan.resolve(first, first.key).index == 1 && scan.resolve(second, first.key).index == 0 &&
            scan.resolve(invalid, first.key).status == TrayStatus::Stale &&
            scan.resolve(first, restarted.key).status == TrayStatus::Stale &&
            scan.resolve(conflict, first.key).status == TrayStatus::Stale &&
            scan.resolve(changed, first.key).status == TrayStatus::Stale, "strict target evidence");
    TrayOrganizer tray(query);
    auto rows = tray.select(owner, 0);
    const auto find = [&](const wchar_t* text) {
        return std::find_if(rows.begin(), rows.end(), [=](const Row& row) {
            return row.action == Action::Tray && row.text.find(text) != std::wstring::npos;
        });
    };
    const auto choose = [&](const wchar_t* text) {
        const auto item = find(text);
        require(item != rows.end(), "missing tray recovery or item");
        const auto value = item->value;
        rows = tray.select(owner, value);
        if (!rows.empty()) tray.beforePopup(rows);
        return value;
    };
    const auto ticket = [&] {
        MSG event{};
        waitFor([&] { return PeekMessageW(&event, owner, TrayOrganizer::ready, TrayOrganizer::ready, PM_REMOVE); },
                "tray status completion missing");
        return event.wParam;
    };
    const auto finish = [&] {
        const auto id = ticket();
        rows = tray.complete(id);
        require(tray.complete(id).empty(), "duplicate completion");
        if (!rows.empty()) tray.beforePopup(rows);
    };
    const auto status = [&](const wchar_t* text) {
        auto it = find(text);
        require(it != rows.end() && TrayOrganizer::isNotice(*it) && find(L"重新读取系统托盘") != rows.end() &&
                find(L"任务栏设置") != rows.end(), "missing distinct status, retry or system settings");
    };
    snapshot = {TrayStatus::Ready, {first, second, conflict, invalid}};
    choose(L"读取可见系统托盘");
    finish();
    status(L"2 个托盘项身份重复");
    status(L"1 个托盘项已失效");
    require(rows.size() == 6 && rows.front().text.ends_with(L"同名项") && find(L"冲突项") == rows.end(),
            "duplicate runtime erased unrelated item or became actionable");
    choose(L"同名项");
    const auto run = choose(L"运行系统托盘项");
    finish();
    require(actions == 1 && rows.empty() && tray.select(owner, run).empty(), "unique selection or replay");
    rows = tray.select(owner, 0);
    snapshot = {TrayStatus::Ready, {first, first}};
    choose(L"读取可见系统托盘");
    finish();
    status(L"身份重复");
    const auto before = requests.load();
    choose(L"身份重复");
    require(rows.empty() && requests == before && actions == 1, "notice invoked provider");
    rows = tray.select(owner, 0);
    snapshot = {TrayStatus::Ready, {invalid}};
    choose(L"读取可见系统托盘");
    finish();
    status(L"已失效");
    snapshot = {TrayStatus::Ready, {}};
    choose(L"重新读取系统托盘");
    finish();
    status(L"当前没有");
    snapshot = {TrayStatus::ReadFailed, {first}};
    choose(L"重新读取系统托盘");
    finish();
    status(L"读取系统托盘失败");
    require(find(L"同名项") == rows.end(), "partial scan became actionable");
    snapshot = {TrayStatus::Ready, std::vector<TrayButton>(VG_TRAY_LIMIT + 1, first)};
    choose(L"重新读取系统托盘");
    finish();
    status(L"读取系统托盘失败");
    for (const auto& replacement : {restarted, changed, conflict, second, first}) {
        snapshot = {TrayStatus::Ready, {first}};
        choose(L"重新读取系统托盘");
        finish();
        choose(L"同名项");
        snapshot = {TrayStatus::Ready, {replacement}};
        if (replacement == first) snapshot.items.push_back(first);
        const auto command = choose(L"运行系统托盘项");
        finish();
        status(replacement == first ? L"身份重复" : L"已失效");
        require(actions == 1 && tray.select(owner, command).empty(), "changed target or stale click dispatched");
    }
    snapshot = {TrayStatus::Ready, {first}};
    choose(L"重新读取系统托盘");
    finish();
    choose(L"同名项");
    snapshot = {TrayStatus::InvokeFailed};
    choose(L"运行系统托盘项");
    const auto late = ticket();
    tray.menuClosed();
    rows = tray.quick();
    status(L"操作未能确认");
    const auto prior = requests.load();
    require(tray.complete(late).empty(), "late action republished");
    rows = tray.quick();
    require(find(L"操作未能确认") == rows.end() && requests == prior && actions == 1, "action retried");
    vg_register_tray_policy(nullptr);
    std::puts("R3 tray: unique survivor, duplicate runtimes, restart, stale, empty, failed, retry and one action passed");
}

// A private menu receives real keyboard messages. Only the recorded shell
// client and the synthetic provider above participate in the restart.
struct Popup {
    HWND owner{};
    Menu menu;
    std::optional<TrayOrganizer> organizer;
    std::optional<Row> chosen;
    unsigned dismissed{}, f4{};

    static LRESULT CALLBACK receive(HWND window, UINT msg, WPARAM w, LPARAM l)
    {
        auto* self = reinterpret_cast<Popup*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (self && msg == Menu::selected) {
            self->chosen = self->menu.take(w);
            return 0;
        }
        if (self && msg == Menu::dismissed) {
            self->organizer->cancel();
            ++self->dismissed;
            return 0;
        }
        if (self && msg == WM_KEYDOWN && w == VK_F4) {
            if (!IsWindowVisible(self->menu.window) && self->dismissed == self->f4 + 1) ++self->f4;
            return 0;
        }
        return DefWindowProcW(window, msg, w, l);
    }

    void create()
    {
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = receive;
        wc.lpszClassName = L"VitraR5TrayOwner";
        require(RegisterClassW(&wc) != 0, "register test owner");
        owner = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP,
                                0, 0, 1, 1, nullptr, nullptr, wc.hInstance, nullptr);
        require(owner && menu.create(owner), "private tray menu");
        SetWindowLongPtrW(owner, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    }

    ~Popup()
    {
        if (owner) DestroyWindow(owner);
    }

    void show(std::vector<Row> rows)
    {
        require(!rows.empty(), "no tray rows");
        organizer->beforePopup(rows);
        for (auto& row : rows)
            if (TrayOrganizer::isNotice(row)) row.enabled = false;
        menu.show(std::move(rows), 400, 540, {0, 0, 800, 600}, 1);
        require(IsWindowVisible(menu.window) && GetCapture() == menu.window, "tray popup not open");
    }

    uint64_t pick(const wchar_t* text, bool next = false)
    {
        chosen.reset();
        if (next) SendMessageW(menu.window, WM_KEYDOWN, VK_DOWN, 0);
        SendMessageW(menu.window, WM_KEYDOWN, VK_RETURN, 0);
        require(chosen && chosen->action == Action::Tray && chosen->text.find(text) != std::wstring::npos &&
                !IsWindowVisible(menu.window), "wrong keyboard tray selection");
        return chosen->value;
    }

    WPARAM ticket() const
    {
        MSG event{};
        waitFor([&] { return PeekMessageW(&event, owner, TrayOrganizer::ready, TrayOrganizer::ready, PM_REMOVE); },
                "no tray worker message");
        return event.wParam;
    }

    void presentation(unsigned count)
    {
        SendMessageW(menu.window, WM_KEYDOWN, VK_F4, 0);
        require(dismissed == count && f4 == count && !IsWindowVisible(menu.window) &&
                GetCapture() != menu.window, "F4 did not dismiss and forward exactly once");
    }
};

void interleaved()
{
    vg_register_tray_policy(policy);
    Popup ui;
    ui.create();
    Tray client(record);
    shell.add = shell.v4 = true;
    client.start(ui.owner);
    expect({NIM_ADD, NIM_SETVERSION}, "test icon registration");
    const auto restarted = RegisterWindowMessageW(L"TaskbarCreated");
    const auto initial = actions.load();
    TrayButton current{{ui.owner, 71, 900, {1, 9}}, L"测试项", 42};
    WPARAM late{};
    uint64_t priorCommand{};
    for (int pass = 0; pass < 2; ++pass) {
        // Recreate the organizer on the same owner and repeat the same
        // navigation. Per-object counters used to alias both old tickets.
        auto& tray = ui.organizer.emplace(query);
        snapshot = {TrayStatus::Ready, {current}};
        ui.show(tray.select(ui.owner, 0));
        ui.show(tray.select(ui.owner, ui.pick(L"读取可见")));
        ui.show(tray.complete(ui.ticket()));
        ui.show(tray.select(ui.owner, ui.pick(L"测试项")));
        const auto event = client.handle(restarted, 0, 0);
        expect({NIM_ADD, NIM_SETVERSION}, "shell restart during open details");
        require(event && event->action == Tray::Action::None && IsWindowVisible(ui.menu.window),
                "restart itself dispatched a command");
        ++current.key.started; // Same PID, area, runtime, label and preference.
        snapshot = {TrayStatus::Ready, {current}};
        const auto before = requests.load();
        if (pass) require(tray.select(ui.owner, priorCommand).empty(), "replayed old row");
        const auto command = ui.pick(L"运行系统托盘项");
        require((!pass || command != priorCommand) && tray.select(ui.owner, command).empty(), "invoke row reused");
        const auto receipt = ui.ticket();
        require(requests == before + 1 && actions == initial, "restarted Explorer inherited an invocation");
        if (pass) {
            require(tray.complete(late).empty() && receipt != late && !IsWindowVisible(ui.menu.window),
                    "old invoke ticket consumed the new response");
            tray.menuClosed();
            require(tray.complete(receipt).empty(), "closed details reopened on late failure");
        }
        priorCommand = command;
        late = receipt;
    }
    auto& tray = *ui.organizer;
    const auto retry = [&] {
        auto rows = tray.quick();
        require(TrayOrganizer::isNotice(rows.front()) && rows.front().text.find(L"已失效") != std::wstring::npos,
                "stale notice missing on explicit revisit");
        ui.show(std::move(rows));
        ui.show(tray.select(ui.owner, ui.pick(L"重新读取", true)));
    };
    retry();
    const auto queued = ui.ticket(); // Posted, but not yet delivered to the organizer.
    ui.presentation(1);
    require(tray.complete(queued).empty() && !IsWindowVisible(ui.menu.window), "F4 republished queued results");
    ui.show(tray.select(ui.owner, 0));
    ui.show(tray.select(ui.owner, ui.pick(L"读取可见")));
    const auto fresh = ui.ticket();
    require(tray.complete(late).empty() && tray.complete(queued).empty() && IsWindowVisible(ui.menu.window),
            "stale replies replaced a new waiting menu");
    ui.show(tray.complete(fresh));
    holdRead = true;
    ui.show(tray.select(ui.owner, ui.pick(L"重新读取", true)));
    waitFor([] { return reading.load() != 0; }, "reread never reached provider");
    const auto thread = OpenThread(SYNCHRONIZE, FALSE, reading.load());
    require(thread != nullptr, "reread worker witness");
    ui.presentation(2);
    const auto joined = WaitForSingleObject(thread, 3000);
    CloseHandle(thread);
    holdRead = false;
    MSG leftover{};
    require(joined == WAIT_OBJECT_0 && sawCancel && !IsWindowVisible(ui.menu.window) &&
            !PeekMessageW(&leftover, ui.owner, TrayOrganizer::ready, TrayOrganizer::ready, PM_REMOVE),
            "cancelled reread posted a new menu");
    ui.show(tray.select(ui.owner, 0));
    ui.show(tray.select(ui.owner, ui.pick(L"读取可见")));
    ui.show(tray.complete(ui.ticket()));
    ui.show(tray.select(ui.owner, ui.pick(L"测试项")));
    const auto run = ui.pick(L"运行系统托盘项");
    require(tray.select(ui.owner, run).empty(), "current invoke returned rows");
    const auto done = ui.ticket();
    require(tray.complete(done).empty() && tray.complete(done).empty() && tray.select(ui.owner, run).empty() &&
            actions == initial + 1 && !IsWindowVisible(ui.menu.window), "fresh action not exactly once");
    client.stop();
    expect({NIM_DELETE}, "recorded icon leaked");
    const auto menu = ui.menu.window;
    require(DestroyWindow(ui.owner) && !IsWindow(menu), "private popup survived owner");
    ui.owner = nullptr;
    vg_register_tray_policy(nullptr);
    std::printf("R5 tray restarts=2 F4=%u reread_queued=1 reread_cancelled=1 stale_invocations=0 "
                "fresh_invocations=%u residual_menus=%d\n", ui.f4, actions.load() - initial, int(IsWindow(menu)));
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
    require(TrayOrganizer::isNotice(rows.front()) &&
            std::any_of(rows.begin(), rows.end(), [](const Row& row) {
                return row.text.find(L"任务栏设置") != std::wstring::npos && !TrayOrganizer::isNotice(row);
            }) && launches == 1,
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
        reliability(owner);
        Gdiplus::GdiplusStartupInput options;
        ULONG_PTR token{};
        require(Gdiplus::GdiplusStartup(&token, &options, nullptr) == Gdiplus::Ok, "private menu graphics");
        interleaved();
        Gdiplus::GdiplusShutdown(token);
        organize(owner);
        std::puts("Dock tray: shortcuts, background provider, order, selection, cancellation and fallback passed");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Dock tray: %s\n", error.what());
        result = 1;
    }
    DestroyWindow(owner);
    return result;
}
