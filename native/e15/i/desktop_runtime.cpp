#include "desktop_runtime.h"
#include "shell_manager.h"
#ifdef VITRA_GUARD_FIXTURE
#include "guard_runtime.h"
#endif
#include "widgets.h"
#include "quick_settings.h"
#include "../u/experience.h"
#include "../r/window.h"
#include "bar.h"
#include "displays.h"
#include "layout.h"
#include "profile_directory.h"
#include "vitra_desktop_store.h"
#include <algorithm>
#include <map>
#include <utility>

extern "C" void __cdecl vg_register_desktop_store(VgDesktopCallback cb)
{
    vitra::desktop_store::callback.store(cb);
}

namespace vitra::e15 {
namespace {
using Layout = std::vector<Placement>;
constexpr uint64_t trayToken = UINT64_MAX;
bool protectedSurface(HWND h)
{
    DWORD affinity{};
    return h && GetWindowDisplayAffinity(h, &affinity) && affinity == WDA_EXCLUDEFROMCAPTURE;
}

std::wstring foregroundName(HWND window)
{
    DWORD pid{};
    if (!window || !GetWindowThreadProcessId(window, &pid) || pid == GetCurrentProcessId()) return L"琉境";
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return L"桌面";
    wchar_t path[1024]{};
    DWORD n = ARRAYSIZE(path);
    bool ok = QueryFullProcessImageNameW(process, 0, path, &n);
    CloseHandle(process);
    if (!ok) return L"桌面";
    std::wstring name = std::filesystem::path(path).stem().wstring();
    return _wcsicmp(name.c_str(), L"explorer") ? name : L"资源管理器";
}

bool different(ShellStatus a, ShellStatus b)
{
    return a.preference != b.preference || a.effective != b.effective ||
           a.issue != b.issue || a.guarded != b.guarded || a.reveals != b.reveals;
}
} // namespace

struct DesktopRuntime::Impl {
    HWND owner;
    dock::Bar& dockBar;
    dock::Displays& displays;
    const bool production, primary;
    bool started{}, busy{}, stopped{}, pending{}, writable{}, fresh{}, dirty{true}, geometry{true};
    bool capture{}, suspended{true}, demo{}, trayHeld{}, controlsReady{}, desktopReady{}, stopRequested{};
    i9::CaptureState phase{i9::CaptureState::Stopped};
    i9::RecoveryResult recovery;
    std::wstring groupStatus, recoveryStatus;
    uint64_t firstScreen{};
    uint64_t nextId{}, observedScan{}, routeEpoch{}, retryRead{}, releaseAt{}, resetScreen{}, nextStatus{};
    std::map<uint64_t, unsigned> edges;
    unsigned edge{}, dpi{96}, readyCount{};
    VgDesktopStore store{};
    Layout items;
    std::optional<Layout> draft;
    dock::DisplayTopology scan;
    Context here{};
    ShellManager shell;
    ShellStatus published{};
    QuickSettings quick;
    Widgets widgets;
    u::Experience ui;
    r::Editor editor;
    r::EditorWindow editorView;
    HWND edit{}, front{};
    RECT work{};
    std::wstring label, app;
    HANDLE watch{INVALID_HANDLE_VALUE};
    struct Deferred { Action action; Context context; uint64_t target; };
    std::optional<Deferred> after;

    Impl(HWND input, dock::Bar& bar, dock::Displays& group, bool real)
        : owner(input), dockBar(bar), displays(group), production(real), primary(!group.satellite()),
          editor([this](Command request, r::Items before, r::Items next) {
              Result result = Result::Stale;
              if (current(request.context) && std::ranges::equal(before, items) &&
                  request.context == editor.context() && (request.action == Action::Apply || request.action == Action::Undo))
                  result = save(next, store.mode);
              return r::Receipt{request, result, store.revision};
          }),
          editorView(editor, {
              [this] { return allocate(); },
              [this](Context ctx, std::optional<r::Items> next) {
                  draft.reset();
                  if (next && current(ctx)) draft.emplace(next->begin(), next->end());
                  changed();
              },
              [this] { enterPresentation(); }
          }) {}

    void changed()
    {
        dirty = true;
        if (!stopped && !pending) pending = PostMessageW(owner, wake, 0, 0) != FALSE;
    }
    void stopCapture()
    {
        stopRequested = true;
        changed(); // A missed wake is covered by the normal state check.
    }
    bool enterPresentation() { return displays.requestPresentation(); }
    bool shellEnabled() const
    {
#ifdef VITRA_GUARD_FIXTURE
        // Only the separately linked fixture entry can bind the simulated
        // taskbar. Quick settings and other production ports stay disabled.
        return guard::plan != nullptr;
#else
        return production;
#endif
    }
    void defer(Action action, Context ctx, uint64_t id = 0)
    {
        after = Deferred{action, ctx, id};
        changed();
    }
    uint64_t allocate()
    {
        do {
            if (nextId == UINT64_MAX) return 0;
            ++nextId;
        } while (std::ranges::any_of(items, [this](auto& p) { return p.id == nextId; }));
        return nextId;
    }
    Context context(uint64_t screen) const { return {screen, here.topology, here.revision, here.epoch}; }
    bool current(Context ctx) const
    {
        return !stopped && !suspended && !geometry && !displays.isolated() &&
               routeEpoch == displays.identityEpoch() && observedScan == displays.topology().revision &&
               ctx == context(ctx.screen) &&
               ctx.screen && scan.resolve(0, ctx.screen);
    }
    bool top(uint64_t id) const
    {
        return std::ranges::any_of(items, [id](auto& p) {
            return p.kind == Surface::TopBar && p.screen == id && p.visible;
        });
    }
    void invalidate()
    {
        after.reset();
        draft.reset();
        editorView.invalidate();
        edit = nullptr;
        ui.dismiss();
        widgets.dismiss();
        dirty = true;
    }
    void load()
    {
        VgDesktopStore data{};
        if (displays.isolated() || desktop_store::load(data) != 1 || data.count > maxPlacements) {
            data = {};
            data.mode = 1;
            data.safe = 1;
        }
        if (store.mode && store.revision == data.revision && store.mode == data.mode && store.safe == data.safe) return;
        invalidate();
        bool externalMode = store.mode && store.mode != data.mode;
        if (externalMode) recoveryStatus.clear();
        store = data;
        items.clear();
        for (unsigned i = 0; i < data.count; ++i) {
            const auto& p = data.items[i];
            items.push_back({p.id, p.screen, Surface(p.kind), p.x, p.y, p.width, p.height,
                             !!p.locked, !!p.visible, Style(p.style)});
        }
        writable = !store.safe && validLayout(items) && (primary || data.revision);
        here.revision = data.revision;
        if (externalMode && started) shell.select(ShellMode::Coexist);
        geometry = true;
    }

    Result save(r::Items next, unsigned mode)
    {
        if (!writable || !current(here) || !validLayout(next)) return Result::Blocked;
        uint64_t scope{};
        if (vg_profile_scope(&scope) < 0) return Result::Stale;
        for (const auto& [screen, side] : edges)
            if (screen != here.screen && displays.desktopEdgeFor(screen) != side) return Result::Stale;
        VgDesktopStore out{};
        out.revision = store.revision;
        out.mode = mode;
        for (const auto& p : next)
            out.items[out.count++] = {p.id, p.screen, p.x, p.y, p.width, p.height, unsigned(p.kind),
                                       unsigned(p.style), unsigned(p.locked), unsigned(p.visible)};
        Layout committed(next.begin(), next.end());
        const auto result = desktop_store::commit(out);
        if (result != 1) {
            retryRead = 0;
            changed();
            return result < 0 ? Result::Conflict : Result::Failed;
        }
        store = out;
        here.revision = out.revision;
        items = std::move(committed);
        resetScreen = 0;
        draft.reset();
        changed();
        return Result::Accepted;
    }

    bool eligible(bool fullscreen) const
    {
        return writable && desktopReady && !stopped && !geometry && !displays.isolated() &&
               routeEpoch == displays.identityEpoch() && observedScan == displays.topology().revision &&
               IsWindow(ui.panel()) && (fullscreen || !top(here.screen) || IsWindowVisible(ui.bar()));
    }

    bool readyForShell(bool fullscreen) const
    {
        const auto total = displays.topology().matches.size();
        const bool routesReady = (total == 1 || displays.enabled()) && scan.matches.size() == total &&
            std::ranges::all_of(scan.matches, [&](const auto& m) {
                if (m.identity != dock::ScreenIdentity::Unique) return false;
                if (m.screen.key == here.screen) return true;
                const auto edgeAtLayout = edges.find(m.screen.key);
                return edgeAtLayout != edges.end() && displays.desktopEdgeFor(m.screen.key) == edgeAtLayout->second;
            });
        return i9::entriesReady(eligible(fullscreen), dockBar.trayReady(), !store.fresh,
                                total, std::size_t(readyCount) + 1, routesReady);
    }

    void showRecovery()
    {
        if (recovery.relinquished()) recoveryStatus = L"已让出控制，保留系统更改";
        else if (recovery.journal == i9::RecoveryJournal::Missing)
            recoveryStatus = L"无待恢复项，保留当前设置";
        else recoveryStatus = L"已恢复 Windows 任务栏";
        if (recovery.preference != i9::PreferenceWrite::Saved)
            recoveryStatus += L" · 共存偏好未保存";
        changed();
    }

    Result mode(ShellMode requested)
    {
        if (!primary) {
            if (requested != ShellMode::Coexist) return Result::Blocked;
            const auto sent = displays.requestHub(dock::Displays::Hub::Restore);
            recoveryStatus = sent ? L"已请求主 Dock 恢复，请在主屏确认结果" : L"未联系到主 Dock，恢复未确认";
            changed();
            return sent ? Result::Accepted : Result::Failed;
        }
        if (!shellEnabled()) return Result::Blocked;
        if (requested == ShellMode::Coexist) {
            // Restore first, even with an invalid profile. A hub request
            // before the first tick must also disarm startup takeover.
            trayHeld = false;
            const bool ok = shell.select(requested);
            recovery = shell.recovery();
            if (!ok || !recovery.settled()) {
                recoveryStatus = L"恢复未确认，请重试或使用独立恢复命令";
                changed();
                return Result::Failed;
            }
            if (store.safe || !writable) recovery.preference = i9::PreferenceWrite::NotRequested;
            else if (store.mode == unsigned(requested) || save(items, unsigned(requested)) == Result::Accepted)
                recovery.preference = i9::PreferenceWrite::Saved;
            else recovery.preference = i9::PreferenceWrite::Failed;
            showRecovery();
            return Result::Accepted;
        }
        if (!shell.recovery().settled() || shell.status().issue == ShellIssue::RecoveryPending)
            return Result::Blocked;
        // A notification or a heartbeat expiry can invalidate a previously
        // good sample between ticks, even when the preference is unchanged.
        const auto recheck = [&] {
            if (started && !suspended && readyForShell(false)) return true;
            shell.tick(false);
            changed();
            return false;
        };
        if (!recheck()) return Result::Blocked;
        recoveryStatus.clear();
        if (store.mode != unsigned(requested)) {
            const auto result = save(items, unsigned(requested));
            if (result != Result::Accepted) return result;
            if (!recheck()) return Result::Blocked;
        }
        if (!shell.select(requested)) {
            changed();
            return Result::Failed;
        }
        changed();
        return Result::Accepted;
    }
    bool revealTray()
    {
        if (!primary) return displays.requestHub(dock::Displays::Hub::Tray);
        if (!shellEnabled() || (!shell.status().guarded && shell.status().effective == ShellMode::Coexist))
            return true;
        if (!trayHeld && !shell.reveal(trayToken)) return false;
        trayHeld = true;
        releaseAt = GetTickCount64() + 400;
        return true;
    }
    Result change(u::Intent intent)
    {
        const auto& c = intent.command;
        const auto ctx = c.context;
        if (!writable || !current(ctx) || IsWindow(edit)) return Result::Blocked;
        if (c.action == Action::AddTopBar) {
            for (const auto& p : items)
                if (p.kind == Surface::TopBar && p.screen == ctx.screen) return Result::Conflict;
            Layout next = items;
            next.push_back({allocate(), ctx.screen, Surface::TopBar, 0, 0, 160, 40, false, intent.visible.value_or(true)});
            return save(next, store.mode);
        }
        if (c.action == Action::Update && intent.visible) {
            Layout next = items;
            for (auto& p : next)
                if (p.id == c.target && p.screen == ctx.screen && p.kind == Surface::TopBar && !p.locked) {
                    p.visible = *intent.visible;
                    return save(next, store.mode);
                }
        }
        const auto ok = editor.load(ctx, scan, items);
        if (ok != Result::Accepted) return ok;
        if (c.action == Action::Undo && resetScreen == ctx.screen) return editor.undo();
        bool changedDraft = false;
        switch (c.action) {
        case Action::AddClock: case Action::AddCalendar:
            changedDraft = editor.add(allocate(), c.action == Action::AddClock ? Surface::Clock : Surface::Calendar, ctx.screen);
            break;
        case Action::Update:
            if (auto* p = editor.find(c.target); p && intent.visible && *intent.visible != p->visible)
                changedDraft = editor.show(c.target);
            break;
        case Action::Remove: changedDraft = editor.remove(c.target); break;
        case Action::Reset:
            if (intent.reset && intent.reset->screen == ctx.screen && editor.reset(intent.reset->id)) {
                const auto* p = editor.find(intent.reset->id);
                changedDraft = p && *p == *intent.reset;
            }
            break;
        default: break;
        }
        if (!changedDraft) { editor.cancel(); return Result::Blocked; }
        const auto result = editor.apply();
        if (c.action == Action::Reset && result == Result::Accepted) resetScreen = ctx.screen;
        return result;
    }

    Result route(u::Intent intent)
    {
        const auto& cmd = intent.command;
        auto ctx = cmd.context;
        if (protective(cmd.action)) {
            if (cmd.action == Action::RestoreWindows) return mode(ShellMode::Coexist);
            if (cmd.action == Action::Exit) PostMessageW(owner, WM_CLOSE, 0, 0);
            else if (cmd.action == Action::StopCapture) stopCapture();
            else return enterPresentation() ? Result::Accepted : Result::Failed;
            return Result::Accepted;
        }
        if (!ui.current(cmd)) return Result::Stale;
        const auto ok = checkCommand(cmd, context(ctx.screen), cmd.request, items, !suspended && !stopped);
        if (ok != Result::Accepted) return ok;
        switch (cmd.action) {
        case Action::OpenControlCenter: case Action::OpenComponentCenter: break;
        case Action::OpenEditor:
            if (!writable || !current(ctx) || IsWindow(edit)) return Result::Blocked;
            [[fallthrough]];
        case Action::OpenCalendar: case Action::OpenSettings:
            defer(cmd.action, ctx);
            break;
        case Action::SelectImmersive: case Action::SelectFusion:
            if (!writable || !current(ctx)) return Result::Blocked;
            return mode(cmd.action == Action::SelectImmersive ? ShellMode::Immersive : ShellMode::Fusion);
        case Action::RevealTaskbar:
            if (intent.tray) defer(cmd.action, ctx);
            else if (!shell.reveal(cmd.request)) return Result::Failed;
            break;
        default: return change(intent);
        }
        return Result::Accepted;
    }

    bool create()
    {
        u::Routes routes;
        routes.route = [this](u::Intent intent) {
            const auto result = route(intent);
#ifdef VITRA_GUARD_FIXTURE
            const auto& c = intent.command;
            if (shellEnabled() && (c.action == Action::RestoreWindows ||
                                  c.action == Action::AddClock || c.action == Action::AddCalendar ||
                                  c.action == Action::SelectFusion || c.action == Action::SelectImmersive)) {
                SetPropW(owner, L"TestI91Action", HANDLE(UINT_PTR(c.action)));
                SetPropW(owner, L"TestI91Screen", HANDLE(c.context.screen));
                SetPropW(owner, L"TestI91Topology", HANDLE(c.context.topology));
                SetPropW(owner, L"TestI91Revision", HANDLE(c.context.revision + 1));
                SetPropW(owner, L"TestI91Result", HANDLE(UINT_PTR(result)));
                SetPropW(owner, L"TestI91Lease", HANDLE(recovery.lease));
                SetPropW(owner, L"TestI91Failure", HANDLE(UINT_PTR(recovery.failure) + 1));
                SetPropW(owner, L"TestI91Preference", HANDLE(UINT_PTR(recovery.preference) + 1));
                SetPropW(owner, L"TestI91Request", HANDLE(c.request));
            }
#endif
            return result;
        };
        routes.release = [this](Command c) { shell.release(c.request); };
        routes.shortcut = [this](u::Shortcut what, Context ctx, uint64_t id) {
            if (!production || !current(ctx) || ctx != here) return Result::Blocked;
            const auto result = quick.invoke(what, id);
            changed();
            return result;
        };
        routes.shellAvailable = shellEnabled() && primary;
        routes.dockMoveAvailable = true;
        routes.preview = [this](Context ctx, uint64_t id) -> std::optional<Placement> {
            r::Editor scratch({});
            if (!current(ctx) || scratch.load(ctx, scan, items) != Result::Accepted || !scratch.reset(id)) return {};
            if (auto* p = scratch.find(id); p && p->screen == ctx.screen) return *p;
            return {};
        };
        if (!ui.create(owner, std::move(routes))) return false;
        SetWindowDisplayAffinity(ui.bar(), WDA_EXCLUDEFROMCAPTURE);
        SetWindowDisplayAffinity(ui.panel(), WDA_EXCLUDEFROMCAPTURE);
        WidgetRoutes callbacks;
        callbacks.stopCapture = [this] { enterPresentation(); };
        callbacks.exclusionFailed = [this] { stopCapture(); };
        callbacks.timeChanged = [this] { changed(); };
        callbacks.pin = [this] { defer(Action::AddCalendar, here); };
        callbacks.hide = [this](uint64_t id) { defer(Action::Update, here, id); };
        if (!widgets.create(owner, std::move(callbacks))) return false;
        dockBar.desktopRoutes([this] { return revealTray(); });
        const auto root = dock::profileRoot();
        if (!root.empty() && !displays.isolated())
            watch = FindFirstChangeNotificationW(root.c_str(), FALSE, FILE_NOTIFY_CHANGE_FILE_NAME);
        load();
        return true;
    }

    void dispatch(Deferred d)
    {
        if (!current(d.context)) return;
        if ((d.action == Action::OpenSettings || d.action == Action::RevealTaskbar) &&
            !IsWindowVisible(owner) && !SendMessageW(owner, dock::Bar::reveal, 0, 0)) return;
        bool ok = true;
        switch (d.action) {
        case Action::OpenCalendar:
            ok = widgets.openCalendar(ui.timeButton(), ui.timeButton());
            break;
        case Action::OpenSettings: PostMessageW(owner, WM_KEYDOWN, VK_F2, 0); break;
        case Action::RevealTaskbar: dockBar.openTray(); break;
        case Action::OpenEditor:
            if (IsWindow(edit) || !writable || editor.load(d.context, scan, items) != Result::Accepted) { ok = false; break; }
            edit = editorView.create(owner);
            if (!edit) { ok = false; break; }
            SetWindowDisplayAffinity(edit, WDA_EXCLUDEFROMCAPTURE);
            if (capture && !protectedSurface(edit)) { editorView.invalidate(); ok = false; break; }
            ShowWindow(edit, SW_SHOW);
            SetForegroundWindow(edit);
            break;
        case Action::Update: case Action::AddCalendar: {
            u::Intent intent{{d.action, d.context, 1, d.target}};
            if (d.action == Action::Update) intent.visible = false;
            ok = change(intent) == Result::Accepted;
            break;
        }
        default: break;
        }
        if (!ok) dockBar.notice(L"未完成操作，请检查窗口保护或重新打开组件中心");
    }

    bool areas()
    {
        const auto& source = displays.topology();
        observedScan = source.revision;
        auto next = source;
        edges.clear();
        uint64_t key{};
        label = L"当前屏幕";
        work = {};
        const auto monitor = displays.screen();
        for (auto& match : next.matches) {
            auto& s = match.screen;
            const auto side = s.handle == monitor ? std::optional{edge} : displays.desktopEdgeFor(s.key);
            if (match.identity != dock::ScreenIdentity::Unique || !s.handle || !s.key || !s.dpi || !side) {
                match.identity = dock::ScreenIdentity::Incomplete;
                continue;
            }
            MONITORINFO info{sizeof(info)};
            if (GetMonitorInfoW(s.handle, &info)) s.work = info.rcWork;
            // During a manual reveal keep the original editor projection
            // until the token is released. A monitor change still wins.
            if (shell.status().reveals && s.handle == monitor && here.screen == s.key &&
                routeEpoch == displays.identityEpoch()) {
                for (const auto& old : scan.matches) {
                    if (old.screen.key == s.key && old.screen.dpi == s.dpi &&
                        EqualRect(&old.screen.monitor, &s.monitor)) {
                        s.work = old.screen.work;
                        s.work.top -= MulDiv(52, int(s.dpi), 96);
                        work = s.work;
                        key = s.key;
                        label = s.label.empty() ? L"当前屏幕" : s.label;
                        dpi = s.dpi;
                        edges[s.key] = *side;
                        s.work = old.screen.work;
                        break;
                    }
                }
                if (key) continue;
            }
            const auto margin = MulDiv(92, int(s.dpi), 96);
            edges[s.key] = *side;
            switch (dock::layout::popupEdge(*side)) {
            case lume_dock::Edge::Top: s.work.top += margin; break;
            case lume_dock::Edge::Left: s.work.left += margin; break;
            case lume_dock::Edge::Right: s.work.right -= margin; break;
            default: s.work.bottom -= margin; break;
            }
            if (s.handle == monitor) {
                work = s.work;
                key = s.key;
                label = s.label.empty() ? L"当前屏幕" : s.label;
                dpi = s.dpi;
            }
            // Stable widget origin even if the user toggles the top bar.
            s.work.top += MulDiv(52, int(s.dpi), 96);
        }
        if (!key && !production && monitor) {
            MONITORINFO info{sizeof(info)};
            if (GetMonitorInfoW(monitor, &info)) {
                key = 1;
                work = info.rcWork;
                dpi = GetDpiForWindow(owner);
                next.matches = {{{monitor, key, true, label, info.rcMonitor, work, dpi}}};
                next.matches[0].screen.work.top += MulDiv(52, int(dpi), 96);
            }
        }
        geometry = false;
        dirty = true;
        // A scan number is not a layout generation. Keep a live editor
        // across equivalent five-second rescans and clock/theme changes.
        if (here.topology && here.screen == key && routeEpoch == displays.identityEpoch() &&
            std::ranges::equal(scan.matches, next.matches, [](const auto& a, const auto& b) {
                const auto& x = a.screen;
                const auto& y = b.screen;
                return a.identity == b.identity && x.key == y.key && x.handle == y.handle &&
                    x.dpi == y.dpi && x.primary == y.primary && x.label == y.label &&
                    EqualRect(&x.work, &y.work) && EqualRect(&x.monitor, &y.monitor);
            })) return false;
        routeEpoch = displays.identityEpoch();
        next.revision = ++here.topology;
        scan = std::move(next);
        here.screen = key;
        return true;
    }

    void publish()
    {
        dirty = false;
        u::Snapshot state;
        const bool visible = top(here.screen);
        auto status = shell.status();
        if (!shellEnabled())
            status = {ShellMode::Coexist, ShellMode::Coexist, ShellIssue::None};
        else if (!primary)
            status = {ShellMode(store.mode), ShellMode::Unknown, ShellIssue::UnknownOwner};
        published = status;
        const auto view = draft ? r::Items(*draft) : r::Items(items);
        auto area = work;
        area.top += MulDiv(52, int(dpi), 96);
        controlsReady = widgets.update(here, area, dpi, view, visible, suspended, capture);
        auto screen = [&](uint64_t id, const std::wstring& name) {
            return u::Display{context(id), name, writable && id && !displays.isolated(),
                              resetScreen == id && editor.canUndo()};
        };
        state.here = screen(here.screen, label);
        for (const auto& m : scan.matches)
            if (m.identity == dock::ScreenIdentity::Unique && m.screen.key != here.screen)
                state.others.push_back(screen(m.screen.key, m.screen.label));
        state.work = work;
        state.dpi = dpi;
        state.system = status;
        if (shellEnabled() && primary && !store.safe && store.mode) state.system.preference = ShellMode(store.mode);
        state.recoveryStatus = recoveryStatus;
        state.recoveryOperation = recovery.operation;
        state.fresh = fresh && firstScreen == here.screen;
        state.suspended = suspended;
        state.committed = items;
        state.dockHandoff = !primary || dockBar.trayReady();
        state.time = widgets.time();
        state.date = widgets.date();
        state.app = app;
        switch (phase) {
        case i9::CaptureState::Active: state.captureStatus = L"本屏玻璃采集会话已开启"; break;
        case i9::CaptureState::Stopping: state.captureStatus = L"本屏正在停止采集"; break;
        case i9::CaptureState::Unconfirmed: state.captureStatus = L"本屏停采超时 · 未确认"; break;
        case i9::CaptureState::Stopped: state.captureStatus = L"本屏采集已停止"; break;
        }
        if (demo && !primary) state.captureStatus += L" · 全组状态请查看主屏";
        if (!groupStatus.empty()) state.captureStatus += L" · " + groupStatus;
        if (production && !suspended) quick.project(state);
        ui.update(std::move(state));
        controlsReady = controlsReady && IsWindow(ui.panel()) && (!visible || IsWindowVisible(ui.bar()));
    }

    void tick(uint64_t epoch, unsigned side, i9::CaptureState nextPhase, bool unavailable, bool fullscreen,
              bool presenting, unsigned count, const std::wstring& group)
    {
        if (stopped || busy) return;
        busy = true;
        struct Reset { bool& flag; ~Reset() { flag = false; } } reset{busy};
        pending = false;
        const auto now = GetTickCount64();
        if (edit && !IsWindow(edit)) edit = nullptr;
        if (trayHeld && now >= releaseAt && !dockBar.trayOpen()) {
            shell.release(trayToken);
            trayHeld = false;
        }
        const bool notified = watch != INVALID_HANDLE_VALUE && WaitForSingleObject(watch, 0) == WAIT_OBJECT_0;
        if (notified && !FindNextChangeNotification(watch)) {
            FindCloseChangeNotification(watch);
            watch = INVALID_HANDLE_VALUE;
        }
        if (notified || now >= retryRead) {
            retryRead = now + (watch == INVALID_HANDLE_VALUE ? 3000 : 60000);
            load();
        }
        const bool blocked = unavailable || fullscreen || displays.isolated();
        if (observedScan != displays.topology().revision || side != edge || readyCount != count) geometry = true;
        if (primary && displays.enabled() && !geometry) {
            for (const auto& match : displays.topology().matches) {
                auto key = match.screen.key;
                if (key == here.screen || match.identity != dock::ScreenIdentity::Unique) continue;
                auto it = edges.find(key);
                if (displays.desktopEdgeFor(key) != (it == edges.end() ? std::nullopt : std::optional{it->second}))
                    geometry = true;
            }
        }
        edge = side;
        readyCount = count;
        const bool changedArea = geometry && areas();
        if (changedArea || unavailable || displays.isolated()) desktopReady = false;
        if (changedArea || suspended != blocked || here.epoch != epoch || demo != presenting) {
            invalidate();
            here.epoch = epoch;
            suspended = blocked;
            demo = presenting;
        }
        if (phase != nextPhase || groupStatus != group) {
            phase = nextPhase;
            groupStatus = group;
            // Keep protecting every surface until the owner actually exits.
            capture = phase != i9::CaptureState::Stopped;
            dirty = true;
        }
        if (store.fresh && writable && current(here)) {
            const Layout initial{{allocate(), here.screen, Surface::TopBar, 0, 0, 160, 40}};
            fresh = save(initial, store.mode) == Result::Accepted;
            firstScreen = here.screen;
            if (!fresh) writable = false;
        }
        const auto window = GetForegroundWindow();
        if (window != front && !suspended && top(here.screen)) {
            front = window;
            auto name = foregroundName(window);
            if (name != app) { app = std::move(name); dirty = true; }
        }
        if (now >= nextStatus && IsWindowVisible(ui.panel())) { dirty = true; nextStatus = now + 2000; }
        if (dirty) publish();
        if (stopped) return;
        // A fullscreen app suppresses visuals, not an already validated
        // session. A lock, loss of route or unready surface still disarms it.
        if (!suspended) desktopReady = current(here) && controlsReady;
        if (!primary) displays.desktopEdge(eligible(fullscreen) ? std::optional{edge} : std::nullopt);
        if (primary && shellEnabled()) {
            if (auto intent = displays.takeHub()) {
                if (*intent == dock::Displays::Hub::Restore) mode(ShellMode::Coexist);
                else if (!suspended && !demo) dispatch({Action::RevealTaskbar, here});
            }
            const bool ready = readyForShell(fullscreen);
            if (!started) {
                started = true;
                shell.start(owner, ShellMode(store.mode), ready);
            } else shell.tick(ready);
#ifdef VITRA_GUARD_FIXTURE
            if ((GetPropW(owner, L"TestI91Ready") != nullptr) != ready) {
                const auto receipt = shell.recovery();
                SetPropW(owner, L"TestI91YieldedLease", HANDLE(receipt.relinquished() ? receipt.lease : 0));
                if (ready) SetPropW(owner, L"TestI91Ready", owner);
                else RemovePropW(owner, L"TestI91Ready");
            }
#endif
            // The independent command can settle a retained lease after
            // an earlier menu attempt failed. Drop its stale warning only
            // for a verified result from the same transaction.
            const auto retry = shell.recovery();
            if (recovery.lease && !recovery.settled() && retry.lease == recovery.lease &&
                retry.settled() && retry.operation != recovery.operation) {
                recovery = retry;
                if (!store.safe && writable && store.mode == unsigned(ShellMode::Coexist))
                    recovery.preference = i9::PreferenceWrite::Saved;
                showRecovery();
            }
            if (different(published, shell.status())) changed();
        }
        if (auto queued = std::exchange(after, {}); queued && !stopped) dispatch(*queued);
    }

    void stop()
    {
        if (stopped) return;
        stopped = true;
        if (!primary) displays.desktopEdge({});
        dockBar.desktopRoutes({});
        shell.stop();
        invalidate();
        widgets.shutdown();
        if (watch != INVALID_HANDLE_VALUE) FindCloseChangeNotification(watch);
    }
};

DesktopRuntime::DesktopRuntime(HWND owner, dock::Bar& bar, dock::Displays& displays, bool production)
    : impl(std::make_unique<Impl>(owner, bar, displays, production)) {}
DesktopRuntime::~DesktopRuntime() { stop(); }
bool DesktopRuntime::create() { return impl->create(); }
bool DesktopRuntime::takeStop() { return std::exchange(impl->stopRequested, false); }
void DesktopRuntime::tick(uint64_t epoch, unsigned edge, i9::CaptureState capture, bool suspended,
                          bool fullscreen, bool demo, unsigned count, const std::wstring& group)
{
    impl->tick(epoch, edge, capture, suspended, fullscreen, demo, count, group);
}
void DesktopRuntime::refresh() { impl->geometry = true; impl->widgets.refresh(); impl->changed(); }
void DesktopRuntime::invalidate() { impl->invalidate(); }
bool DesktopRuntime::translate(MSG& msg) { return impl->editorView.translate(msg); }
bool DesktopRuntime::interacting() const
{
    return IsWindowVisible(impl->ui.panel()) || IsWindowVisible(impl->edit) || IsWindowVisible(impl->widgets.popup());
}
bool DesktopRuntime::excluded() const
{
    const auto result=1+2*protectedSurface(impl->ui.bar())+4*protectedSurface(impl->ui.panel())+
           8*(!IsWindow(impl->edit) || protectedSurface(impl->edit))+16*impl->widgets.excluded();
    if(result!=31) SetPropW(impl->owner,L"surfaceFlags",HANDLE(UINT_PTR(result)));
    return result==31;
}
void DesktopRuntime::open(bool focusBar)
{
    if (impl->stopped || impl->suspended) return;
    if (IsWindow(impl->edit)) { SetForegroundWindow(impl->edit); return; }
    if (!focusBar || !impl->ui.focusBar(impl->owner)) impl->ui.openCenter(impl->owner);
}
void DesktopRuntime::restore()
{
    const auto result = impl->mode(ShellMode::Coexist);
    impl->dockBar.notice(result == Result::Blocked ? L"此处不可操作，请检查系统集成状态" :
                        impl->recoveryStatus.c_str());
}
void DesktopRuntime::stop() { impl->stop(); }
} // namespace vitra::e15
