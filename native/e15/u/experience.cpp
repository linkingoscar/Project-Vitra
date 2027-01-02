#include "internal.h"
#include <atomic>
#include <cwchar>
#include <tuple>
#include <utility>

namespace vitra::e15::u {
namespace {
Id request()
{
    static std::atomic<Id> serial{};
    Id value;
    do { value = ++serial; } while (!value);
    return value;
}

PCWSTR name(ShellMode mode)
{
    switch (mode) {
    case ShellMode::Immersive: return L"沉浸";
    case ShellMode::Fusion: return L"融合";
    case ShellMode::Coexist: return L"共存";
    default: return L"启动中";
    }
}

PCWSTR issue(ShellIssue value)
{
    switch (value) {
    case ShellIssue::None: return L"";
    case ShellIssue::MissingGuard: return L"守护未就绪，请恢复 Windows 任务栏";
    case ShellIssue::UnknownOwner: return L"无法确认任务栏归属，请稍后重试";
    case ShellIssue::MissingTray: return L"托盘不可用，请临时显示任务栏";
    case ShellIssue::UnreadyScreen: return L"部分屏幕未就绪，请检查显示器";
    case ShellIssue::BackupFailed: return L"无法备份任务栏，请检查写入权限";
    case ShellIssue::Unconfirmed: return L"未确认接管，请恢复 Windows 任务栏";
    case ShellIssue::UserOverride: return L"系统设置已更改，琉境已让出控制";
    case ShellIssue::RecoveryPending: return L"上次恢复未完成，请立即恢复";
    default: return L"启动中";
    }
}

void restoreFocus(HWND target)
{
    if (target && GetWindowThreadProcessId(target, nullptr) == GetCurrentThreadId() &&
        IsWindowVisible(target) && IsWindowEnabled(target)) SetFocus(target);
}

std::wstring component(const Placement& p)
{
    return (p.kind == Surface::Clock ? L"时钟 " : L"月历 ") + std::to_wstring(p.id);
}

std::wstring geometry(const Placement& p)
{
    wchar_t text[96]{};
    std::swprintf(text, std::size(text), L"位置 %.1f, %.1f　尺寸 %.1f × %.1f",
                  p.x, p.y, p.width, p.height);
    return text;
}

std::wstring appearance(const Placement& p)
{
    return std::wstring(p.visible ? L"显示　·　" : L"隐藏　·　") +
           (p.style == Style::Solid ? L"纯色" : p.style == Style::Glass ? L"玻璃" : L"跟随主题");
}

// Repeated health polls must not cancel a press or rebuild window regions.
// A changed target, endpoint or layout still invalidates the old gesture.
bool sameSnapshot(const Snapshot& a, const Snapshot& b)
{
    const auto display = [](const Display& x, const Display& y) {
        return x.context == y.context && x.writable == y.writable &&
               x.canUndoReset == y.canUndoReset && x.name == y.name;
    };
    const auto fields = [](const Snapshot& s) {
        return std::tie(s.suspended, s.dpi, s.fresh, s.dockHandoff, s.audioEndpoint,
            s.system.preference, s.system.effective, s.system.issue, s.system.guarded, s.system.reveals,
            s.app, s.time, s.date, s.power, s.network, s.sound, s.captureStatus, s.recoveryStatus,
            s.recoveryOperation, s.committed);
    };
    return EqualRect(&a.work, &b.work) && display(a.here, b.here) && fields(a) == fields(b) &&
           std::equal(a.others.begin(), a.others.end(), b.others.begin(), b.others.end(), display);
}
} // namespace

Experience::Experience() : impl(std::make_unique<Impl>()) {}
Experience::~Experience() = default;
HWND Experience::bar() const { return impl->bar; }
HWND Experience::panel() const { return impl->panel; }
HWND Experience::timeButton() const
{
    return IsWindowVisible(bar()) ? GetDlgItem(bar(), int(Item::Calendar)) : nullptr;
}
void Experience::dismiss() { impl->close(false); }
void Experience::update(Snapshot state) { impl->update(std::move(state)); }
bool Experience::reply(Command cmd, Result result) { return impl->reply(cmd, result); }
bool Experience::current(Command cmd) const { return impl->pending == cmd; }

bool Experience::create(HWND owner, Routes routes)
{
    if (!routes.route || !routes.release || !routes.shortcut || !owner || impl->owner) return false;
    impl->routes = std::move(routes);
    return impl->create(owner);
}

bool Experience::openCenter(HWND returnTo)
{
    if (!impl->available()) return false;
    impl->close(false);
    impl->returnTo = returnTo ? returnTo : impl->owner;
    impl->submit(Action::OpenControlCenter);
    return impl->pending || !impl->pages.empty();
}

bool Experience::focusBar(HWND returnTo)
{
    if (!impl->available() || !IsWindowVisible(bar())) return false;
    impl->close(false);
    impl->barReturn = returnTo ? returnTo : impl->owner;
    return impl->focus(bar());
}

bool Experience::Impl::available() const
{
    return bar && panel && !state.suspended && !IsRectEmpty(&state.work);
}

const Display* Experience::Impl::display() const
{
    const Display* found = state.here.context.screen == selected ? &state.here : nullptr;
    for (const auto& screen : state.others) {
        if (screen.context.screen != selected) continue;
        if (found || screen.context.topology != state.here.context.topology) return nullptr;
        found = &screen;
    }
    return found;
}

const Placement* Experience::Impl::top() const
{
    for (const auto& p : state.committed)
        if (p.screen == state.here.context.screen && p.kind == Surface::TopBar) return &p;
    return nullptr;
}

void Experience::Impl::release()
{
    if (auto held = std::exchange(reveal, {})) routes.release(*held);
}

bool Experience::Impl::validReview() const
{
    const auto* target = display();
    return review && state.here.writable && state.here.context.screen && target && target->writable &&
           target->context == review->context && validLayout(state.committed) &&
           std::find(state.committed.begin(), state.committed.end(), review->before) != state.committed.end();
}

void Experience::Impl::preview(Id id)
{
    const auto* target = display();
    if (!routes.preview || !target || !target->writable || !selected) return feedback(Result::Blocked);
    for (const auto& p : state.committed) {
        if (p.id != id || p.screen != selected || p.locked || p.kind == Surface::TopBar) continue;
        const auto next = routes.preview(target->context, id);
        if (!next || !validLayout(std::span(&*next, 1)) || next->id != p.id ||
            next->screen != p.screen || next->kind != p.kind || next->locked != p.locked)
            return feedback(Result::Invalid);
        review = Review{target->context, p, *next};
        return push(Page::Review, {Item::ResetItem, id});
    }
    feedback(Result::Stale);
}

bool Experience::Impl::visible() const
{
    if (const auto* p = top()) return p->visible;
    return state.fresh && (state.system.issue == ShellIssue::Starting ||
                           state.system.preference == ShellMode::Immersive);
}

void Experience::Impl::update(Snapshot next)
{
    if (available() && !pending && !review && palette == currentPalette() &&
        bool(IsWindowVisible(bar)) == visible() && sameSnapshot(state, next)) return;
    const bool changed = state.here.context.screen != next.here.context.screen ||
                         state.here.context.topology != next.here.context.topology;
    // Do not turn a press into a command against a replacement snapshot.
    if (auto captured = GetCapture(); captured && (IsChild(panel, captured) || IsChild(bar, captured)))
        SendMessageW(captured, WM_CANCELMODE, 0, 0);
    if (changed || next.suspended || IsRectEmpty(&next.work)) close(false);
    const bool expired = state.here.context.epoch != next.here.context.epoch;
    if (changed || expired || next.suspended || (state.system.reveals && !next.system.reveals)) release();
    if (state.captureStatus != next.captureStatus || state.recoveryStatus != next.recoveryStatus ||
        state.recoveryOperation != next.recoveryOperation || state.system.issue != next.system.issue ||
        state.system.effective != next.system.effective) message.clear();
    state = std::move(next);
    if (review && (expired || !validReview())) {
        review.reset();
        pages.pop_back();
        pending.reset();
        message = L"布局已变化，请重新预览";
    }
    if (pages.empty()) selected = state.here.context.screen;
    if (pending) {
        const auto* screen = display();
        const bool local = pending->context.screen == state.here.context.screen;
        if (expired || (local ? state.here.context != pending->context :
                         !screen || !screen->writable || screen->context != pending->context)) {
            pending.reset();
            message = L"状态已变化，请重试";
        }
    }
    if (!bar || !panel) return;
    if (!available()) {
        ShowWindow(bar, SW_HIDE);
        barReturn = nullptr;
        return;
    }
    renderBar();
    if (!pages.empty()) renderPanel();
}

void Experience::Impl::rows(std::wstring& title, std::vector<Row>& list) const
{
    const auto& sys = state.system;
    const auto& local = state.here;
    const auto add = [&](Item item, std::wstring text, bool enabled = true, Id id = 0) {
        list.push_back({{item, id}, std::move(text), enabled});
    };
    const auto note = [&](std::wstring text) {
        add(Item::Note, std::move(text), false, list.size() + 1);
    };
    const bool writable = local.writable && local.context.screen && validLayout(state.committed);
    const bool starting = sys.issue == ShellIssue::Starting || sys.issue > ShellIssue::RecoveryPending ||
                          sys.preference == ShellMode::Unknown;
    const bool handoff = state.dockHandoff ||
        (!starting && sys.preference == ShellMode::Coexist && sys.effective == ShellMode::Coexist &&
         !sys.reveals && sys.issue == ShellIssue::None);
    const bool toggle = writable && (top() || state.committed.size() < maxPlacements) &&
                        (!visible() || handoff);
    const auto actual = !routes.shellAvailable ? L"此屏幕不可接管" : starting ? L"启动中" :
        sys.issue == ShellIssue::Unconfirmed ||
        sys.issue == ShellIssue::RecoveryPending ? L"未确认" : name(sys.effective);
    switch (pages.back().page) {
    case Page::Menu:
        title = L"琉境";
        add(Item::Center, L"桌面与组件");
        if (state.fresh) add(Item::Welcome, L"首次使用　·　认识琉境");
        add(Item::Tray, L"系统托盘");
        add(Item::Settings, L"材质与 Dock 设置");
        add(Item::Integration, L"系统集成");
        add(Item::Restore, L"立即恢复 Windows 任务栏");
        if (!state.recoveryStatus.empty()) note(state.recoveryStatus);
        add(Item::Exit, L"退出琉境");
        break;
    case Page::Welcome:
        title = L"欢迎使用琉境";
        note(L"新装默认沉浸。纯色下也能使用桌面。");
        note(L"点顶栏时间查看月历，用 F4 进入演示并停采。");
        if (routes.dockMoveAvailable) {
            note(L"聚焦 Dock 固定项，按 Ctrl+Shift+M 移位。");
            note(L"方向键移动，PgUp / PgDn 翻页，Enter 确认。");
        }
        add(Item::Widgets, L"添加第一个桌面组件");
        add(Item::Settings, L"调整材质与 Dock");
        add(Item::Integration, L"了解系统集成");
        add(Item::Restore, L"立即恢复 Windows 任务栏");
        break;
    case Page::Center:
        title = L"控制中心";
        if (!state.captureStatus.empty()) note(state.captureStatus);
        add(Item::ToggleBar, visible() ? L"隐藏顶栏" : L"显示顶栏", toggle);
        if (visible() && !handoff) note(L"请先恢复 Windows 任务栏，再隐藏顶栏");
        add(Item::Widgets, L"组件中心");
        add(Item::Editor, L"编辑桌面布局", writable);
        add(Item::Settings, L"材质与 Dock 设置");
        add(Item::Integration, std::wstring(L"系统集成　·　实际 ") + actual);
        add(Item::Devices, L"更多　·　托盘与设备");
        add(Item::Stop, L"停止采集");
        add(Item::Present, L"进入演示并停采　 F4");
        if (state.fresh) add(Item::Welcome, L"首次使用　·　认识琉境");
        if (!state.recoveryStatus.empty()) note(state.recoveryStatus);
        if (!starting && sys.issue != ShellIssue::None) note(issue(sys.issue));
        break;
    case Page::Widgets: {
        title = L"组件中心";
        const auto* target = display();
        const bool edit = writable && selected && target && target->writable;
        const bool room = edit && state.committed.size() < maxPlacements;
        add(Item::Screens, L"目标屏幕　·　" + (target ? target->name : std::wstring(L"请重新选择")));
        if (!edit) note(L"此屏幕不可写，请选择可用屏幕");
        else if (!room) note(L"布局已满，请先移除一个组件");
        add(Item::Clock, L"添加时钟", room);
        add(Item::Month, L"添加月历", room);
        add(Item::Editor, L"编辑桌面布局", edit);
        if (routes.preview) add(Item::Reset, L"恢复组件默认布局…", writable);
        if (edit && target->canUndoReset) add(Item::Undo, L"撤销本屏上次恢复");
        for (const auto& p : state.committed) {
            if (p.screen != selected || p.kind == Surface::TopBar) continue;
            const auto label = component(p);
            add(Item::Toggle, (p.visible ? L"隐藏 " : L"显示 ") + label, edit, p.id);
            add(Item::Remove, L"仅移除此组件　·　" + label, edit, p.id);
        }
        break;
    }
    case Page::Screens: case Page::ResetScreens: {
        title = pages.back().page == Page::Screens ? L"选择目标屏幕" : L"恢复默认　·　选择屏幕";
        const auto choice = [&](const Display& s) {
            bool ok = s.context.screen && s.writable && s.context.topology == local.context.topology;
            add(Item::Screen, s.name + (ok ? L"" : L"　·　不可用"), ok, s.context.screen);
        };
        choice(local);
        for (const auto& s : state.others) choice(s);
        break;
    }
    case Page::ResetItems: {
        title = L"选择要恢复的组件";
        const auto* target = display();
        if (!target || !target->writable || !writable) {
            note(L"此屏幕不可用，请返回重新选择");
            break;
        }
        note(L"仅恢复 " + target->name + L" 上选中的一个组件");
        for (const auto& p : state.committed)
            if (p.screen == selected && p.kind != Surface::TopBar)
                add(Item::ResetItem, component(p) + (p.locked ? L"　·　已锁定" : L""), !p.locked, p.id);
        if (list.size() == 1) note(L"此屏幕没有桌面组件");
        break;
    }
    case Page::Review: {
        title = L"恢复预览　·　" + display()->name;
        const auto& before = review->before;
        const auto& after = review->after;
        note(component(before) + L"　·　单位 DIP");
        note(L"当前　" + appearance(before));
        note(geometry(before));
        note(L"恢复后　" + appearance(after));
        note(geometry(after));
        note(L"保留文件、固定项和历史状态。可撤销一步。");
        add(Item::Confirm, before == after ? L"已是默认布局" : L"只恢复此组件", before != after);
        break;
    }
    case Page::Devices:
        title = L"托盘与设备";
        add(Item::Tray, L"系统托盘");
        add(Item::Network, L"网络设置　·　" + (state.network.empty() ? L"状态未知" : state.network));
        add(Item::Sound, L"声音设置　·　" + (state.sound.empty() ? L"状态未知" : state.sound));
        add(Item::Power, L"电源设置　·　" + (state.power.empty() ? L"状态未知" : state.power));
        if (state.audioEndpoint) {
            add(Item::Mute, L"切换静音", true, state.audioEndpoint);
            add(Item::Quieter, L"降低音量", true, state.audioEndpoint);
            add(Item::Louder, L"提高音量", true, state.audioEndpoint);
        }
        break;
    case Page::Integration: {
        title = L"设置　·　系统集成";
        note(starting ? L"系统集成启动中" :
            std::wstring(L"偏好 ") + name(sys.preference) + L"　·　实际 " + actual);
        note(std::wstring(sys.guarded ? L"守护已就绪" : L"守护未就绪") +
             L"　·　临时显示 " + std::to_wstring(sys.reveals));
        if (!starting && sys.issue != ShellIssue::None) note(issue(sys.issue));
        if (!routes.shellAvailable) note(L"此屏幕无法接管任务栏，可立即恢复 Windows");
        if (!state.recoveryStatus.empty()) note(state.recoveryStatus);
        const bool choose = writable && routes.shellAvailable && !starting &&
                            sys.issue != ShellIssue::RecoveryPending;
        add(Item::Show, L"临时显示任务栏", choose && !reveal);
        add(Item::Return, L"归还临时显示", reveal.has_value());
        add(Item::Restore, L"立即恢复 Windows 任务栏");
        add(Item::Immersive, L"沉浸　·　由琉境接管", choose);
        add(Item::Fusion, L"融合　·　系统自动隐藏", choose);
        add(Item::Coexist, L"共存　·　沿用 Windows 设置");
        break;
    }
    }
}

void Experience::Impl::feedback(Result result)
{
    switch (result) {
    case Result::Accepted: message.clear(); break;
    case Result::Stale: message = L"目标已变化，请重试"; break;
    case Result::Conflict: message = L"布局已更改，请重新载入"; break;
    case Result::Blocked: message = L"当前不可用，请检查状态后重试"; break;
    case Result::Invalid: message = L"请求无效，请刷新后重试"; break;
    default: message = L"操作失败，请重试"; break;
    }
    if (!pages.empty()) renderPanel();
    else if (result != Result::Accepted && available() && IsChild(bar, GetFocus())) {
        pages.push_back({Page::Menu, {Item::Menu}});
        renderPanel({}, true);
    }
}

void Experience::Impl::submit(Action action, Id target, std::optional<bool> desired, bool tray)
{
    const bool safe = protective(action);
    if (pending && !safe) return;
    const bool widget = action == Action::Reset || action == Action::Undo ||
        action == Action::AddClock || action == Action::AddCalendar ||
        action == Action::Remove || (action == Action::Update && (!top() || target != top()->id)) ||
        (action == Action::OpenEditor && !pages.empty() && pages.back().page == Page::Widgets);
    const auto* screen = widget ? display() : &state.here;
    if (!screen || (widget && (!screen->writable || !state.here.writable ||
                               !state.here.context.screen))) return feedback(Result::Blocked);
    const Command cmd{action, screen->context, request(), target};
    const auto status = checkCommand(cmd, screen->context, cmd.request, state.committed, true);
    if (status != Result::Accepted) return feedback(status);
    if (safe) pending.reset();
    else pending = cmd;
    forTray = tray;
    const auto result = routes.route({cmd, desired, tray,
        action == Action::Reset ? std::optional{review->after} : std::nullopt});
    if (safe) {
        if (action == Action::RestoreWindows || action == Action::Exit ||
            action == Action::EnterPresentation) release();
        if (action == Action::EnterPresentation || action == Action::Exit) close(false);
        if (!pages.empty()) {
            if (result && *result != Result::Accepted) return feedback(*result);
            message = action == Action::RestoreWindows ? L"已请求恢复，等待系统确认" : L"已请求停采，等待确认";
            renderPanel();
        }
        return;
    }
    if (result) reply(cmd, *result);
    else if (pending) {
        message = L"正在处理…";
        if (!pages.empty()) renderPanel();
    }
}

bool Experience::Impl::reply(Command cmd, Result result)
{
    const auto* screen = cmd.context.screen == state.here.context.screen ? &state.here : display();
    if (!pending || !screen || !matchesReply(*pending, cmd, screen->context)) return false;
    pending.reset();
    message.clear();
    if (result != Result::Accepted) {
        if (cmd.action == Action::Reset) back();
        feedback(result);
        return true;
    }
    switch (cmd.action) {
    case Action::Reset:
        review.reset();
        while (!pages.empty() && pages.back().page != Page::Widgets) pages.pop_back();
        if (!pages.empty()) renderPanel({Item::Reset}, true);
        break;
    case Action::RevealTaskbar:
        if (forTray) close(false);
        else {
            reveal = cmd;
            if (!pages.empty()) renderPanel();
        }
        break;
    case Action::OpenControlCenter:
        push(Page::Center, {Item::Center});
        break;
    case Action::OpenComponentCenter:
        selected = state.here.context.screen;
        push(Page::Widgets, {Item::Widgets});
        break;
    case Action::OpenSettings: case Action::OpenCalendar: case Action::OpenEditor:
        close(false);
        break;
    default:
        if (!pages.empty()) renderPanel();
        break;
    }
    return true;
}

void Experience::Impl::activate(Key key)
{
    if (!available()) return;
    const auto shortcut = [&](Shortcut action) {
        if (key.id && key.id != state.audioEndpoint) return feedback(Result::Stale);
        const auto result = routes.shortcut(action, state.here.context, key.id);
        if (result == Result::Accepted && !key.id) close(false);
        else feedback(result);
    };
    switch (key.item) {
    case Item::Welcome: return push(Page::Welcome, key);
    case Item::Reset: return push(Page::ResetScreens, key);
    case Item::ResetItem: return preview(key.id);
    case Item::Confirm:
        if (!validReview()) return feedback(Result::Stale);
        return submit(Action::Reset);
    case Item::Undo: return submit(Action::Undo);
    case Item::Menu: return push(Page::Menu, key);
    case Item::Center: return submit(Action::OpenControlCenter);
    case Item::Calendar: return submit(Action::OpenCalendar);
    case Item::Widgets: return submit(Action::OpenComponentCenter);
    case Item::Editor: return submit(Action::OpenEditor);
    case Item::Settings: return submit(Action::OpenSettings);
    case Item::Exit: return submit(Action::Exit);
    case Item::Stop: return submit(Action::StopCapture);
    case Item::Present: return submit(Action::EnterPresentation);
    case Item::Integration: return push(Page::Integration, key);
    case Item::Devices: return push(Page::Devices, key);
    case Item::Tray: return submit(Action::RevealTaskbar, 0, {}, true);
    case Item::Power: return shortcut(Shortcut::Power);
    case Item::Sound: return shortcut(Shortcut::Sound);
    case Item::Network: return shortcut(Shortcut::Network);
    case Item::Mute: return shortcut(Shortcut::Mute);
    case Item::Quieter: return shortcut(Shortcut::Quieter);
    case Item::Louder: return shortcut(Shortcut::Louder);
    case Item::Restore: case Item::Coexist: return submit(Action::RestoreWindows);
    case Item::Show: return submit(Action::RevealTaskbar);
    case Item::Return: release(); return feedback(Result::Accepted);
    case Item::Immersive: return submit(Action::SelectImmersive);
    case Item::Fusion: return submit(Action::SelectFusion);
    case Item::Clock: return submit(Action::AddClock);
    case Item::Month: return submit(Action::AddCalendar);
    case Item::ToggleBar:
        if (const auto* p = top()) return submit(Action::Update, p->id, !p->visible);
        return submit(Action::AddTopBar, 0, !visible());
    case Item::Toggle:
        for (const auto& p : state.committed)
            if (p.id == key.id) return submit(Action::Update, p.id, !p.visible);
        return feedback(Result::Stale);
    case Item::Remove: return submit(Action::Remove, key.id);
    case Item::Screens: return push(Page::Screens, key);
    case Item::Screen:
        selected = key.id;
        if (pages.back().page == Page::ResetScreens) return push(Page::ResetItems, key);
        return back();
    case Item::Back: return back();
    case Item::Prev: return turn(-1);
    case Item::Next: return turn(1);
    default: break;
    }
}

void Experience::Impl::push(Page page, Key origin)
{
    if (pages.empty() && !returnTo) returnTo = GetFocus();
    pending.reset();
    message.clear();
    pages.push_back({page, origin});
    renderPanel({page == Page::Review ? Item::Back : Item{}}, true);
}

void Experience::Impl::back()
{
    if (pages.size() < 2) return close(true);
    pending.reset();
    message.clear();
    const auto origin = pages.back().origin;
    if (pages.back().page == Page::Review) review.reset();
    pages.pop_back();
    renderPanel(origin, true);
}

void Experience::Impl::close(bool restore)
{
    pages.clear();
    review.reset();
    pending.reset();
    message.clear();
    if (panel) ShowWindow(panel, SW_HIDE);
    if (restore && available()) restoreFocus(IsWindowVisible(returnTo) ? returnTo : owner);
    returnTo = nullptr;
}

void Experience::Impl::turn(int delta)
{
    if (pages.empty() || capacity <= 0) return;
    auto& offset = pages.back().offset;
    const int next = offset + delta * capacity;
    if (next < 0 || next >= count) return;
    offset = next;
    renderPanel({}, true);
}

} // namespace vitra::e15::u
