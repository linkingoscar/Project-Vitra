#include "bar.h"
#include "displays.h"
#include "identity.h"
#include "layout.h"
#include "profile_directory.h"
#include "launcher/layout_store.h"
#include "launcher/search_bridge.h"
#include "lume_dock_spring.h"

#include <shellscalingapi.h>
#include "desktop_prompt.h"
#include <windowsx.h>
#include <cstring>
#include <objidl.h>
using std::max;
using std::min;
#include <gdiplus.h>

namespace vitra::dock {
namespace {
constexpr UINT resumeCycle = WM_APP + 42;
constexpr UINT afterActivation = WM_APP + 43;
constexpr UINT raiseIcons = WM_APP + 35;
constexpr UINT indexReady = WM_APP + 37;
constexpr UINT frameReady = WM_APP + 48;
constexpr UINT_PTR effectClock = 7352;
double displayPeriod(HMONITOR display)
{
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (!display || !GetMonitorInfoW(display, &info) ||
        !EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode)) return 1. / 60.;
    return layout::framePeriod(mode.dmDisplayFrequency);
}
constexpr const wchar_t* apps[] = {
    L"文件资源管理器", L"Microsoft Edge", L"记事本", L"计算器", L"画图", L"设置", L"终端", L"任务管理器"
};

template<size_t N> std::wstring readText(const uint16_t (&field)[N])
{
    return std::wstring(field, std::find(field, field + N, 0));
}

template<size_t N> bool copyText(uint16_t (&field)[N], const std::wstring& text)
{
    if (text.size() >= N || text.find(L'\0') != std::wstring::npos) return false;
    std::copy(text.begin(), text.end(), field);
    return true;
}
}

Bar::~Bar()
{
    stopping = true;
    cancelTool = cancelIndex = true;
    if (tool.valid()) tool.wait();
    if (indexer.joinable()) indexer.join();
    icons.stop();
    launcherPanel.stop();
    drop.stop();
    tray.stop();
    if (menu.window) DestroyWindow(menu.window);
    if (IsWindow(overlay)) DestroyWindow(overlay);
    if (original) SelectObject(dc, original);
    if (bitmap) DeleteObject(bitmap);
    if (dc) DeleteDC(dc);
    if (gdiplus) Gdiplus::GdiplusShutdown(gdiplus);
}

bool Bar::create()
{
    auto initial = host.takeScene();
    if (!initial) return false;
    scene = *initial;
    motionPreference();
    bindPins();
    Gdiplus::GdiplusStartupInput options;
    if (Gdiplus::GdiplusStartup(&gdiplus, &options, nullptr) != Gdiplus::Ok) return false;
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"VitraDockArt";
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    overlay = CreateWindowExW(WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW |
        WS_EX_TRANSPARENT | WS_EX_NOACTIVATE, wc.lpszClassName, L"", WS_POPUP,
        0, 0, 1, 1, nullptr, nullptr, wc.hInstance, nullptr);
    dc = CreateCompatibleDC(nullptr);
    if (!overlay || !dc || !menu.create(input) || !launcherPanel.create(input, profileDirectory())) return false;
    launcherPanel.setRanker(launcher::rankApps);
    if (const auto dir = profileDirectory(); !dir.empty() && !launcherPanel.pack().readOverrides(dir))
        notice(L"单项图标配置不可用 · 保留原文件");
    icons.start(input);
    if (!displayKey()) tray.start(input);
    shellHook = RegisterWindowMessageW(L"SHELLHOOK");
    if (shellHook && !RegisterShellHookWindow(input)) shellHook = 0;
    drop.start(input, overlay);
    return true;
}

bool Bar::protect(DWORD affinity)
{
    bool a = SetWindowDisplayAffinity(overlay, affinity) != FALSE;
    // Some compositors require affinity to be set before the first
    // UpdateLayeredWindow. Reset only the icon surface, before capture starts.
    DWORD mode{};
    if (affinity && (!a || !GetWindowDisplayAffinity(overlay, &mode) || mode != affinity)) {
        auto style = GetWindowLongPtrW(overlay, GWL_EXSTYLE);
        SetWindowLongPtrW(overlay, GWL_EXSTYLE, style & ~WS_EX_LAYERED);
        SetWindowLongPtrW(overlay, GWL_EXSTYLE, style);
        a = SetWindowDisplayAffinity(overlay, affinity) != FALSE;
        if (!show()) return false;
    }
    const bool b = SetWindowDisplayAffinity(menu.window, affinity) != FALSE;
    const bool c = SetWindowDisplayAffinity(launcherPanel.handle(), affinity) != FALSE;
    return a && b && c;
}

bool Bar::excluded() const
{
    DWORD mode{};
    return GetWindowDisplayAffinity(overlay, &mode) && mode == WDA_EXCLUDEFROMCAPTURE &&
           GetWindowDisplayAffinity(menu.window, &mode) && mode == WDA_EXCLUDEFROMCAPTURE &&
           GetWindowDisplayAffinity(launcherPanel.handle(), &mode) && mode == WDA_EXCLUDEFROMCAPTURE;
}

bool Bar::refreshIcons()
{
    std::vector<IconSource> sources;
    const auto& pack = launcherPanel.pack();
    const auto foreground = GetForegroundWindow();
    for (const auto& tile : art.tiles) {
        if (tile.app < 16) {
            if (!pack.size() && pack.overrides().empty()) continue;
            IconSource source{tile.app, 1, nullptr, 0};
            pack.decorate(source, tile.label);
            if (source.style == IconSource::Style::Pack) sources.push_back(std::move(source));
            continue;
        }
        size_t added = 0;
        const auto pin = pins.find(tile.app);
        auto candidates = catalog.iconSources(tile.app);
        // For a running group prefer the activated window's own icon. Keep
        // the verified pin file first for pinned apps, including web apps.
        if (foreground && pin == pins.end() && candidates.size() > 1) {
            const auto active = std::find_if(candidates.begin(), candidates.end(),
                [foreground](const auto& source) { return source.hwnd == foreground; });
            if (active != candidates.end()) candidates = {*active};
        }
        for (auto& source : candidates) {
            DWORD owner{};
            if (source.file.empty() &&
                (!GetWindowThreadProcessId(source.hwnd, &owner) || owner != source.pid)) continue;
            pack.decorate(source, tile.label, pin == pins.end() ? nullptr : &pin->second);
            sources.push_back(source);
            if (++added == IconCache::sourcesPerApp) break;
        }
    }
    icons.update(sources, int(std::ceil(decodeSize * dpi)), GetTickCount64());
    bool changed = false;
    for (auto& tile : art.tiles) {
        auto image = icons.find(tile.app);
        if (tile.icon.Data() != image.Data()) {
            tile.icon = std::move(image);
            changed = true;
        }
    }
    return changed;
}

void Bar::openIconPack()
{
    dialog = true;
    const auto changed = launcherPanel.choosePack();
    dialog = false;
    if (!changed || stopping || !IsWindowVisible(input)) return;
    refreshIcons();
    notice(launcherPanel.pack().size() ? L"已切换图标包，缺失项使用默认图标" : L"已恢复默认图标");
}

std::vector<Window> Bar::scan()
{
    nextScan = GetTickCount64() + scanInterval;
    auto windows = catalog.scan(priorForeground);
    // A group can keep its ID and count when its representative HWND changes.
    if (refreshIcons()) draw();
    VgDockInventory next{sizeof(VgDockInventory), VG_DOCK_VERSION};
    for (const auto& window : windows) {
        if (next.count == ARRAYSIZE(next.windows)) break;
        auto& item = next.windows[next.count++];
        item.app = window.app;
        item.token = window.token;
        item.active = window.active;
        size_t length = std::min<size_t>(63, window.label.size());
        if (length && IS_HIGH_SURROGATE(window.label[length - 1])) --length;
        std::memcpy(item.label, window.label.data(), length * sizeof(wchar_t));
    }
    if (last.count == next.count &&
        !std::memcmp(last.windows, next.windows, next.count * sizeof(VgDockWindow))) return windows;
    next.revision = last.revision + 1;
    last = next;
    host.inventory(next);
    return windows;
}

void Bar::bindPins()
{
    std::map<uint64_t, Launch> next;
    for (uint32_t i = 0; i < scene.count; ++i) {
        const auto id = scene.items[i].app;
        if (id < 16 || id > 55) continue;
        VgDockPin data{};
        if (host.readPin(id, data) != VG_OK) continue;
        next.emplace(id, Launch{readText(data.label), readText(data.source), readText(data.target),
                                readText(data.args), readText(data.workdir), readText(data.model)});
    }
    if (catalog.bind(next)) nextScan = 0;
    // Removing a pin is reversible and says nothing about installation state.
    // Retire outstanding drafts without deleting the user's per-source override.
    for (const auto& [id, old] : pins)
        if (!next.contains(id) || next.at(id).source != old.source) {
            launcherPanel.pack().invalidate();
            break;
        }
    pins = std::move(next);
}

bool Bar::sync(bool poll)
{
    if (poll && tool.valid()) finishTool();
    if (poll && indexDone) finishIndex();
    if (profileBlocked) return false;
    const auto defer = [&] { return dialog || art.pressed >= 0 || IsWindowVisible(menu.window) || launcherPanel.visible(); };
    if (defer()) return false;
    if (poll) {
        organizer.menuClosed();
        const auto now = GetTickCount64();
        if (pending && now > pending->expires) {
            if (pending->foreground == GetForegroundWindow()) notice(L"窗口列表已变化，请重试");
            pending.reset();
        }
        if (until && now >= until) {
            art.message.clear();
            until = 0;
            draw();
        }
        if (now >= nextScan) {
            const auto opening = previewSession.session;
            auto windows = scan();
            if (opening && opening == previewSerial) refreshPreview(windows);
        }
        // Shell calls during a scan can pump input. Leave the scene queued
        // if an interaction started meanwhile: layout would release capture.
        if (defer()) return false;
    }
    const auto next = host.takeScene();
    if (!next) return deferredLayout;
    if (next->reserved == VG_DOCK_ROLLBACK) {
        adding = 0;
        notice(L"固定列表未保存，已还原");
        observeBinding(input, BindingOutcome::Failed);
    }
    if (pending && next->revision == last.revision) PostMessageW(input, resumeCycle, 0, 0);
    // A focus change can change the next token without moving any tile.
    // Avoid rebuilding pins, regions and glass surfaces for these updates.
    const bool bindingChanged = host.takeBindingChange();
    bool same = !bindingChanged && scene.count == next->count;
    for (uint32_t i = 0; same && i < next->count; ++i) {
        const auto& a = scene.items[i];
        const auto& b = next->items[i];
        // A close can follow a focus change while its WinEvent ticket is
        // still being consumed. Reconcile once more after a cycle settles.
        if (a.cycle_token && b.cycle_token && a.cycle_token != b.cycle_token && (b.flags & 2))
            nextScan = std::min(nextScan, GetTickCount64() + 400);
        same = a.app == b.app && !((a.flags ^ b.flags) & 1) &&
               !std::memcmp(a.label, b.label, sizeof(a.label));
    }
    if (!same) {
        for (uint64_t id = 1; id <= ARRAYSIZE(apps); ++id) {
            if (pinned(id) && std::none_of(next->items, next->items + next->count, [id](const auto& i) {
                return i.app == id && (i.flags & 1);
            })) {
                launcherPanel.pack().invalidate();
                break;
            }
        }
    }
    scene = *next;
    if (same) {
        bool dirty = false;
        for (int i = 0; i < count(); ++i) {
            const auto& item = scene.items[start + i];
            auto& tile = art.tiles[i];
            const bool active = (item.flags & 2) != 0;
            if (active || !item.count) alerts.erase(item.app);
            const bool attention = attentionFor(item);
            dirty |= tile.count != item.count || tile.active != active || tile.attention != attention;
            tile.attention = attention;
            tile.count = item.count;
            tile.active = active;
        }
        observe();
        if (dirty) draw();
        return deferredLayout;
    }
    bindPins();
    if (adding && pinned(adding)) {
        for (uint32_t i = 0; i < scene.count; ++i)
            if (scene.items[i].app == adding) requestedPage = int(i);
        adding = 0;
    }
    if (bindingChanged) {
        notice(L"启动绑定已更新 · 固定顺序不变");
        observeBinding(input, BindingOutcome::Saved);
    }
    return true;
}

// Adapted from MacDock e625164 src/dock/preferences.rs (MIT), Copyright
// (c) 2026 Jayson Christopher Lim. Preview the new grid with existing pixels.
// Only the committed zoom target invalidates the async icon cache.
bool Bar::setStyle(const VgDockStyle& style, bool preview)
{
    if (behavior != style.window_behavior) {
        behavior = style.window_behavior;
        pending.reset();
        cancelEffects();
    }
    const DockMetrics next{style};
    const bool recut = !preview && decodeSize != next.peak();
    if (recut) decodeSize = next.peak();
    if (next == art.metrics) return recut;
    const bool toggle = (art.metrics.strength == 0) != (next.strength == 0);
    art.metrics = next;
    art.resetMotion();
    if (toggle) motionPreference();
    return true;
}

void Bar::layout(Geometry& g, RECT work, float scale)
{
    deferredLayout = false;
    menu.close();
    const float oldDpi = dpi;
    // When an output is ambiguous, retain only the recovery menu. A previous
    // screen's pin labels and icons must not follow the fallback monitor.
    const auto placement = layout::place(work, scale, profileBlocked ? 0 : int(scene.count),
                                         requestedPage < 0 ? start : requestedPage, art.metrics);
    requestedPage = -1;
    dpi = placement.dpi;
    slots = placement.slots;
    start = placement.start;
    const int n = placement.count;
    std::vector<Tile> tiles;
    bool keep = n == count() && oldDpi == dpi && art.row.tiles().size() == art.tiles.size();
    for (int i = 0; i < n; ++i) {
        const auto& item = scene.items[start + i];
        wchar_t label[64]{};
        std::memcpy(label, item.label, sizeof(item.label));
        tiles.push_back({item.app, label, item.count, (item.flags & 2) != 0, {}, attentionFor(item)});
        keep = keep && art.tiles[i].app == item.app;
    }
    // A late placement of the same row must not consume the dwell timer.
    // There may be no further mouse movement while the user waits.
    if (!hoverApp || !tracking || !keep || art.hovered < 0 || art.hovered >= n ||
        tiles[art.hovered].app != hoverApp || !tiles[art.hovered].count ||
        g.dockEdge != art.metrics.edge || !EqualRect(&g.panel, &placement.panel))
        cancelEffects();
    art.tiles = std::move(tiles);
    refreshIcons();
    if (!keep) {
        art.resetMotion();
        pointerX.reset();
        art.hovered = art.pressed = -1;
        art.focused = std::min(art.focused, n);
        layout::advance(art, dpi, {}, 0, reduced, true);
    }
    g.area = work;
    g.dock = true;
    g.dockEdge = art.metrics.edge;
    g.scale = dpi;
    g.radiusDip = 27;
    g.panel = placement.panel;
    observe();
}

void Bar::observe() const
{
    if (profileBlocked || !scene.count) return;
    const auto& item = scene.items[start];
    observeDock(input, item.app, item.count, (item.flags & 2) != 0, item.cycle_token);
}

// MacDock e625164 src/rendering/gfx/surface.rs, present_dirty and
// present_part_alpha (MIT), Copyright (c) 2026 Jayson Christopher Lim.
bool Bar::upload(RECT layer, const RECT* dirty)
{
    POINT at{layer.left, layer.top}, zero{};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, opacity, AC_SRC_ALPHA};
    if (dirty) {
        UPDATELAYEREDWINDOWINFO info{sizeof(info)};
        info.hdcSrc = dc;
        info.psize = &size;
        info.pptSrc = &zero;
        info.pblend = &blend;
        info.dwFlags = ULW_ALPHA;
        info.prcDirty = dirty;
        if (UpdateLayeredWindowIndirect(overlay, &info)) return true;
    }
    if (!UpdateLayeredWindow(overlay, nullptr, &at, &size, dc, &zero, 0, &blend, ULW_ALPHA)) {
        lastLayer = {};
        return false;
    }
    lastLayer = layer;
    return true;
}

bool Bar::setOpacity(BYTE value)
{
    if (opacity == value) return true;
    opacity = value;
    if (!bitmap || !IsWindowVisible(overlay)) return true;
    return !IsRectEmpty(&lastLayer) && upload(lastLayer);
}

bool Bar::draw(bool motionOnly)
{
    RECT rect{};
    if (!GetWindowRect(input, &rect) || !IsWindowVisible(input) || IsIconic(input)) return false;
    const auto layer = layout::overlayRect(rect, dpi, art.metrics);
    const SIZE next{layer.right - layer.left, layer.bottom - layer.top};
    if (next.cx <= 0 || next.cy <= 0) return false;
    if (!bitmap || next.cx != size.cx || next.cy != size.cy) {
        BITMAPINFO info{};
        auto& h = info.bmiHeader;
        h.biSize = sizeof(h);
        h.biWidth = next.cx;
        h.biHeight = -next.cy;
        h.biPlanes = 1;
        h.biBitCount = 32;
        void* bits{};
        auto dib = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!dib) return false;
        auto old = SelectObject(dc, dib);
        if (!old) { DeleteObject(dib); return false; }
        if (!original) original = old;
        if (bitmap) DeleteObject(bitmap);
        pixels = bits;
        bitmap = dib;
        size = next;
    }
    // A synchronous press, notice, or newly decoded icon may draw between
    // two input samples. Track the rectangles actually committed to the DIB.
    if (!motionOnly) art.trackPixels(dpi);
    RECT dirty{};
    const int from = art.pressed, to = art.hovered;
    if (from >= 0 && from < count() && to >= 0 && to < count() && from != to &&
        pinned(art.tiles[from].app) && pinned(art.tiles[to].app)) {
        // Paint the proposed order without allocating another row, copying
        // labels or retaining icons. Restore before any layered-window call.
        struct Preview {
            Art& view;
            int original;
            void move(int dest)
            {
                auto first = view.tiles.begin();
                const int source = view.pressed;
                if (source < dest) std::rotate(first + source, first + source + 1, first + dest + 1);
                else std::rotate(first + dest, first + source, first + source + 1);
                view.pressed = dest;
            }
            ~Preview() { move(original); }
        } preview{art, from};
        preview.move(to);
        dirty = repaintArt(pixels, size.cx, size.cy, dpi, art, true);
    } else {
        const bool full = !motionOnly || !EqualRect(&layer, &lastLayer);
        dirty = repaintArt(pixels, size.cx, size.cy, dpi, art, full);
    }
    if (IsRectEmpty(&dirty)) return true;
    const bool partial = dirty.left || dirty.top || dirty.right != size.cx || dirty.bottom != size.cy;
    return upload(layer, partial ? &dirty : nullptr);
}

bool Bar::show()
{
    // The input HWND has now been placed on the target monitor, including
    // the first show of a satellite Dock on a mixed-refresh desktop.
    const auto display = MonitorFromWindow(input, MONITOR_DEFAULTTONEAREST);
    if (clockDisplay != display) {
        period = displayPeriod(display);
        clockDisplay = display;
    }
    // During resize previews, lifted icons must stay behind the settings buttons.
    return draw() && SetWindowPos(overlay, aboveIcons(), 0, 0, 0, 0,
        SWP_SHOWWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void Bar::hide(bool keepIcons)
{
    movePins.cancel();
    cancelEffects();
    launcherPanel.close();
    organizer.cancel();
    drop.cancel();
    windowsChanged();
    if (keepIcons) icons.suspend();
    else icons.update({}, 1, GetTickCount64());
    for (auto& tile : art.tiles) tile.icon = {};
    pageWheel.Reset();
    clock.Pause();
    animating = false;
    fading = false;
    tracking = false;
    menu.close();
    art.hovered = art.focused = art.pressed = -1;
    art.resetMotion();
    priorForeground = nullptr;
    pending.reset();
    pointerX.reset();
    ShowWindow(overlay, SW_HIDE);
}

bool Bar::interacting() const
{
    return dialog || adding || pending || effects.active() || launcherPanel.visible() || art.pressed >= 0 || GetCapture() == input ||
           IsWindowVisible(menu.window) || (art.focused >= 0 && GetFocus() == input);
}

bool Bar::focusFromLaunch()
{
    // Only focus an already visible, available Dock. Tray reveal can resume
    // capture and must never be used for an external launch.
    if (!toolAllowed(actionEpoch) || !effectsAllowed() || pending || effects.active() ||
        art.pressed >= 0 || GetCapture() == input) return false;
    perform({L"", Action::Focus});
    return true;
}

void Bar::notice(const wchar_t* text)
{
    art.message = text;
    until = GetTickCount64() + 2400;
    draw();
}

void Bar::status(bool live, bool frost, const wchar_t* message)
{
    tray.status(live, frost, presenting);
    art.live = live;
    art.frost = frost;
    if (message) notice(message);
    else {
        art.message.clear();
        until = 0;
        draw();
    }
}

int Bar::hit(LPARAM l) const
{
    return layout::hit({GET_X_LPARAM(l), GET_Y_LPARAM(l)}, art, dpi);
}

DWORD Bar::motionWait(DWORD idleWait, bool interactive)
{
    // WM_TIMER can starve behind a busy queue. Use the same absolute deadline
    // and wait as the host's state check, even when the animation clock sleeps.
    if (hoverApp || effects.active()) {
        const auto now = GetTickCount64();
        if (!interactive || !effectsAllowed()) cancelEffects();
        else if (hoverApp) {
            if (now < hoverDue) idleWait = std::min(idleWait, DWORD(hoverDue - now));
            else {
                const auto app = std::exchange(hoverApp, 0);
                observePreview(input, PreviewStep::Timer, art.hovered);
                if (tracking && art.hovered >= 0 && art.hovered < count() &&
                    art.tiles[art.hovered].app == app) previewWindows(art.hovered, false);
            }
        }
        // Retain the HWND watchdog for modal pumps. Both paths consume the
        // same deadline, and neither schedules work after the popup closes.
        if (effects.active()) {
            if (now >= effectDue) tickEffects();
            if (effects.active()) idleWait = std::min(idleWait, DWORD(std::min<uint64_t>(80, effectDue - now)));
        }
    }
    if (stopping || !needsFrames() || !IsWindowVisible(input) || IsIconic(input)) {
        if (clock.Running()) clock.Pause();
        return idleWait;
    }
    // A snapped reorder can settle after every mouse sample. If a full
    // refresh is already due, consume it before restarting the clock. Keep
    // input and vblank on the same budget, allowing for a little jitter.
    const double sample = lume::platform::windows::AnimationSeconds();
    if (animating && inputChanged && (reduced || sample - lastTick >= period * .90)) {
        advanceFrame(sample);
        if (!needsFrames()) return idleWait;
    }
    // A focus or pointer event can be sent while the shell is dispatching
    // another call. Start the worker only after returning to the UI pump.
    if (!reduced && !clockFailed && !clock.Running()) {
        try { clock.Start(input, frameReady); }
        catch (const std::system_error&) {
            clock.Pause();
            clockFailed = true;
        }
    }
    // Lume's clock coalesces vblanks for this specific monitor. The timed
    // wait is a watchdog only. Neither pointer messages nor it create an
    // independent fixed-rate stream of draws between real refreshes.
    const double interval = period * (clock.Running() && clock.LastVBlank() ? 1.10 : 1.);
    const double now = lume::platform::windows::AnimationSeconds();
    if ((reduced && animating) || now - lastTick >= interval) advanceFrame(now);
    if (!needsFrames()) return idleWait;
    const double left = lastTick + interval - lume::platform::windows::AnimationSeconds();
    return std::min(idleWait, DWORD(std::max(1., std::ceil(1000 * left))));
}

void Bar::advanceFrame(double now)
{
    lastTick = now;
    if (animating) stepMotion(now);
    if (effects.animating()) tickEffects();
    if (fading) PostMessageW(input, visibilityFrame, 0, 0);
    if (!needsFrames()) clock.Pause();
}

void Bar::stepMotion(double now)
{
    inputChanged = false;
    animating = layout::advance(art, dpi, pointerX, (now - frame) * 1000., reduced);
    frame = now;
    if (art.motionChanged && draw(true)) observeDockFrame(input, art.pressed >= 0);
}

void Bar::motionPreference()
{
    BOOL enabled{};
    const bool next = !art.metrics.strength || (!scriptedDockMotion(input) &&
        (!SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) || !enabled));
    if (next == reduced) return;
    reduced = next;
    if (reduced) {
        clock.Pause();
        if (effects.animating()) cancelEffects();
    }
    if (!art.tiles.empty() && IsWindowVisible(input)) scheduleMotion();
}

void Bar::scheduleMotion()
{
    if (animating) return;
    // A snapped drag can settle on every sample. Keep the previous frame's
    // timestamp and cap the integration step on the first frame after idle.
    frame = std::max(frame, lume::platform::windows::AnimationSeconds() - std::min(.016, period));
    animating = true;
}

void Bar::target(int hover, int focus, std::optional<double> pointer)
{
    if (reduced || hover < 0 || hover >= count() || (art.pressed >= 0 && art.pressed != hover)) pointer.reset();
    if (art.hovered == hover && art.focused == focus && pointerX == pointer) return;
    art.hovered = hover;
    art.focused = focus;
    pointerX = pointer;
    inputChanged = true;
    // Coalesce high-rate motion to the newest pointer sample per frame.
    scheduleMotion();
}

bool Bar::pinned(uint64_t app) const
{
    for (uint32_t i = 0; i < scene.count; ++i)
        if (scene.items[i].app == app) return (scene.items[i].flags & 1) != 0;
    return false;
}

void Bar::edit(uint32_t code)
{
    if (profileBlocked) return;
    if (code < 0x200 && pinned(code - 0x100) &&
        std::count_if(scene.items, scene.items + scene.count, [](auto& i) { return i.flags & 1; }) == 1) {
        notice(L"至少保留一个固定应用");
        return;
    }
    if (!host.edit(code)) notice(L"暂时无法更改固定列表");
}

void Bar::page(int direction)
{
    pending.reset();
    const int current = requestedPage < 0 ? start : requestedPage;
    const int next = layout::pageStart(current, slots, int(scene.count), direction);
    if (next == current || art.pressed >= 0) return;
    // Keep start aligned with the displayed row until relayout consumes it.
    requestedPage = next;
    PostMessageW(input, relayout, 0, 0);
}

void Bar::popup(std::vector<Row> rows, int index, std::optional<POINT> at)
{
    cancelEffects();
    launcherPanel.close();
    organizer.beforePopup(rows);
    for (auto& row : rows)
        if (TrayOrganizer::isNotice(row)) row.enabled = false;
    pending.reset();
    listing = false;
    RECT rect{};
    GetWindowRect(input, &rect);
    MONITORINFO info{sizeof(info)};
    const auto anchor = at.value_or(layout::menuAnchor(rect, index, art, dpi));
    const auto monitor = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
    if (!GetMonitorInfoW(monitor, &info)) return;
    UINT dx{}, dy{};
    const float scale = at && SUCCEEDED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dx, &dy)) && dx
        ? dx / 96.f : dpi;
    menu.anchor = index;
    target(-1, -1);
    menu.show(std::move(rows), anchor.x, anchor.y, info.rcWork, scale,
              at ? std::nullopt : std::optional{layout::popupEdge(art.metrics.edge)});
}

void Bar::settings(std::optional<POINT> at)
{
    const Row presentationRow{presenting ? L"✓ 退出演示模式     F4" : L"演示模式 · 停止采集     F4",
                              Action::Presentation};
    const Row retryRow{L"再试玻璃     F5", Action::RetryGlass};
    const auto desktop = [&](std::vector<Row>& rows) {
        if (!trayAccess) return;
        rows.push_back({L"桌面与组件     F8", Action::DesktopCenter});
        if (!displayKey()) rows.push_back({L"立即恢复 Windows 任务栏", Action::RestoreWindows});
    };
    if (profileBlocked) {
        popup({{L"核对屏幕绑定…     F7", Action::RebindDisplay}, presentationRow,
               {L"退出 Vitra Dock", Action::Quit}}, count(), at);
        return;
    }
    if (at) {
        auto shortcuts = organizer.quick();
        desktop(shortcuts);
        shortcuts.push_back({L"琉境设置…", Action::MaterialEditor});
        shortcuts.push_back(presentationRow);
        if (!presenting && !art.live) shortcuts.push_back(retryRow);
        shortcuts.push_back({L"完整 Dock 菜单…", Action::Settings});
        shortcuts.push_back({L"退出 Vitra Dock", Action::Quit});
        popup(std::move(shortcuts), count(), at);
        return;
    }
    std::vector<Row> rows;
    if (start > 0) rows.push_back({L"上一页", Action::Previous});
    if (start + count() < int(scene.count)) rows.push_back({L"下一页", Action::More});
    rows.push_back({L"启动台     F6", Action::Launchpad});
    rows.push_back({L"搜索应用     Ctrl+F", Action::Spotlight});
    rows.push_back({L"文件夹堆栈…", Action::Folders});
    rows.push_back({L"最近使用…", Action::Recents});
    if (!displayKey()) rows.push_back({L"多屏独立 Dock…", Action::Displays});
    if (!displayKey()) rows.push_back({L"核对屏幕绑定…     F7", Action::RebindDisplay});
    rows.push_back({L"自定义图标包…", Action::IconPack});
    if (launcherPanel.pack().canUndo()) rows.push_back({L"撤销上次图标修改", Action::UndoIcon});
    rows.push_back({L"撤销固定应用和排序     Ctrl+Z", Action::UndoPins});
    rows.push_back(presentationRow);
    if (!presenting && !art.live) rows.push_back(retryRow);
    rows.push_back({L"琉境设置…     F2", Action::MaterialEditor});
    rows.push_back({L"撤销上次应用     F3", Action::UndoMaterial});
    rows.push_back({L"整理托盘…", Action::Tray});
    desktop(rows);
    const auto mode = host.dock->visibility.mode();
    rows.push_back({mode == VG_DOCK_AUTO ? L"✓ 自动隐藏 · 收起停采" : L"自动隐藏 · 收起停采",
                    Action::Visibility, VG_DOCK_AUTO});
    rows.push_back({mode == VG_DOCK_AVOID ? L"✓ 最大化时隐藏 · 收起停采" : L"最大化时隐藏 · 收起停采",
                    Action::Visibility, VG_DOCK_AVOID});
    rows.push_back({L"固定应用…", Action::Apps});
    rows.push_back({L"添加程序或快捷方式…", Action::Browse});
    rows.push_back({L"清透玻璃     1", Action::Clear});
    rows.push_back({L"磨砂玻璃     2", Action::Frost});
    rows.push_back({L"纯色 · 停止采集     3", Action::Pause});
    rows.push_back({L"聚焦 Dock", Action::Focus});
    rows.push_back({L"退出 Vitra Dock", Action::Quit});
    popup(std::move(rows), count(), at);
}

void Bar::isolateProfile(bool value)
{
    if (profileBlocked == value) return;
    profileBlocked = value;
    if (!value) return;
    cancelActions();
    cancelIndex = true;
    listing = indexed = completeIndex = false;
    entries.clear();
    launcherPanel.setLayout(std::nullopt);
}

void Bar::startIndex(bool refresh)
{
    if (profileBlocked || stopping || indexer.joinable() || (indexed && !refresh)) return;
    // Coalesce repeated refreshes on the same worker. Clear both the
    // catalog and its writer before any replacement entries can appear.
    entries.clear();
    indexed = completeIndex = false;
    launcherPanel.setLayout(std::nullopt);
    if (!++indexGeneration) ++indexGeneration;
    cancelIndex = indexDone = false;
    try {
        indexer = std::thread([this, generation = indexGeneration] {
            const auto hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            if (SUCCEEDED(hr)) {
                try {
                    auto programs = scriptedPrograms();
                    pendingIndex = programs.empty() ? indexSnapshot(cancelIndex) :
                        detail::programSnapshot({std::move(programs)}, cancelIndex, GetTickCount64() + 5000);
                }
                catch (...) { pendingIndex = {}; }
                CoUninitialize();
            }
            indexDone = true;
            if (!stopping) PostMessageW(input, indexReady, generation, 0);
        });
    } catch (...) {
        indexed = true;
        publishLauncher();
    }
}

void Bar::finishIndex()
{
    // A message is only a wakeup. Publish the vector and completeness together
    // on the UI thread, even when indexing ends while the Dock is hidden.
    if (!indexDone.exchange(false) || !indexer.joinable()) return;
    indexer.join();
    auto result = std::exchange(pendingIndex, {});
    if (stopping || profileBlocked) return;
    if (cancelIndex) {
        if (launcherPanel.visible() || listing) startIndex();
        return;
    }
    entries = std::move(result.entries);
    indexed = true;
    completeIndex = result.complete;
    publishLauncher();
    if (listing && IsWindowVisible(menu.window)) appList();
}

void Bar::publishLauncher()
{
    if (!launcherPanel.visible()) return;
    auto items = launcherItems();
    if (launcherPanel.needsLayout()) prepareLayout(items);
    launcherPanel.update(std::move(items));
}

std::vector<AppEntry> Bar::launcherItems() const
{
    std::vector<AppEntry> items;
    for (uint64_t i = 1; i <= ARRAYSIZE(apps); ++i) items.push_back({apps[i - 1], launcher::builtin(i)});
    for (const auto& [_, pin] : pins) items.push_back({pin.label, pin.source});
    if (indexed) {
        const size_t prefix = items.size();
        for (const auto& item : entries) {
            if (std::none_of(items.begin(), items.begin() + prefix, [&](const AppEntry& app) {
                    return identity::same(app.source, item.source);
                })) items.push_back(item);
        }
    }
    return items;
}

void Bar::openLauncher(Launcher::Page page)
{
    if (profileBlocked || dialog || stopping || !IsWindowVisible(input)) return;
    cancelEffects();
    pending.reset();
    listing = false;
    menu.close();
    target(-1, -1);
    if (page != Launcher::Page::Folders) startIndex(!completeIndex);
    const bool loading = !indexed;
    auto items = launcherItems();
    if (page == Launcher::Page::Grid && !loading) prepareLayout(items);
    if ((art.live && !excluded()) || !launcherPanel.show(page, dpi, std::move(items), loading))
        notice(L"暂时无法打开启动台");
}

void Bar::prepareLayout(std::span<const AppEntry> items)
{
    if (!indexed || !completeIndex || profileBlocked) {
        launcherPanel.setLayout(std::nullopt);
        notice(L"应用列表不完整 · 暂停整理，按 F6 重新读取");
        return;
    }
    auto saved = launcher::loadLayout(profileDirectory(), items, true);
    if (!saved) notice(L"布局不可用 · 已保留原文件，显示默认网格");
    if (!++layoutGeneration) ++layoutGeneration;
    launcherPanel.setLayout(std::move(saved), layoutGeneration);
}

void Bar::recordLaunch(const std::wstring& source)
{
    if (!presenting && !launcherPanel.remember(source)) notice(L"最近使用记录未保存");
}

void Bar::launchSelection(AppEntry selected)
{
    const auto approve = [this, serial = actionEpoch] { return actionCurrent(serial); };
    if (!approve()) return;
    // The query is never interpreted as a path or command. Built-ins and
    // pinned apps go through Catalog, including shortcut revalidation.
    for (uint64_t i = 1; i <= ARRAYSIZE(apps); ++i)
        if (selected.source == launcher::builtin(i)) return perform({L"", Action::New, i});
    for (const auto& [id, app] : pins)
        if (identity::same(selected.source, app.source)) return perform({L"", Action::New, id});
    if (!indexed || std::none_of(entries.begin(), entries.end(), [&](const auto& item) {
            return item.source == selected.source;
        })) return;
    const bool package = selected.source.starts_with(L"shell:AppsFolder\\");
    const auto app = package ? packagedLaunch(selected.source) : resolveLaunch(selected.source);
    if (!approve()) return;
    if (!app) { notice(L"应用已失效或快捷方式不安全"); return; }
    if (!package) {
        auto review = L"启动「" + app->label + L"」？\n\n程序　" + app->target + L"\n来源　" + app->source;
        if (!app->args.empty()) review += L"\n参数　" + app->args;
        if (!app->workdir.empty()) review += L"\n工作目录　" + app->workdir;
        dialog = true;
        const auto action = MessageBoxW(input, review.c_str(), L"琉境 · 确认启动",
            MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_TOPMOST);
        dialog = false;
        if (action != IDYES || !approve()) return;
    }
    const bool launched = package ? startPackaged(*app, approve) : startLaunch(*app, nullptr, nullptr, approve);
    if (!approve()) return;
    if (launched) recordLaunch(selected.source);
    else notice(L"无法启动，目标可能已更改");
    nextScan = 0;
}

void Bar::appList()
{
    startIndex();
    std::vector<Row> rows;
    if (!indexed) {
        rows.push_back({L"正在读取应用列表…", Action::Index});
        rows.push_back({L"选择程序或快捷方式…", Action::Browse});
    } else {
        rows.push_back({L"选择程序或快捷方式…", Action::Browse});
        rows.push_back({L"刷新应用列表", Action::Refresh});
        for (size_t i = 0; i < entries.size(); ++i)
            rows.push_back({entries[i].label, Action::Select, i});
    }
    popup(std::move(rows), count());
    listing = true;
}

void Bar::browse()
{
    const auto serial = actionEpoch;
    dialog = true;
    const auto source = pickProgram(input);
    dialog = false;
    if (!source.empty() && actionCurrent(serial)) addPin(source);
}

bool Bar::packPin(uint64_t id, const Launch& app, VgDockPin& data)
{
    data = {};
    data.app = id;
    return id >= 16 && id <= 55 && copyText(data.label, app.label) && copyText(data.source, app.source) &&
        copyText(data.target, app.target) && copyText(data.args, app.args) &&
        copyText(data.workdir, app.workdir) && copyText(data.model, app.model);
}

void Bar::addPin(const std::wstring& source, const std::wstring& windowModel)
{
    const auto serial = actionEpoch;
    if (adding) { notice(L"正在保存，请稍后重试"); return; }
    auto app = source.starts_with(L"shell:AppsFolder\\") ? packagedLaunch(source) : resolveLaunch(source);
    if (!actionCurrent(serial)) return;
    if (!app) { notice(L"无法解析，请选择本地程序或有效快捷方式"); return; }
    // A window ID is only a grouping hint for its process image. It cannot
    // provide command-line arguments, a file path or a packaged launch.
    if (!windowModel.empty() && !app->target.empty() && app->source == app->target) app->model = windowModel;
    for (const auto& [_, pin] : pins) {
        if (sameLaunch(pin, *app)) { notice(L"该应用已固定"); return; }
        if (app->source != app->target && identity::same(pin.source, app->source)) {
            notice(L"快捷方式已改变，请先取消固定");
            return;
        }
    }
    const auto builtin = catalog.builtin(*app);
    if (builtin && pinned(builtin)) { notice(L"该应用已固定"); return; }
    if (std::count_if(scene.items, scene.items + scene.count, [](auto& i) { return i.flags & 1; }) >= 40) {
        notice(L"已固定 40 个应用");
        return;
    }
    VgDockPin data{};
    data.app = 16;
    while (data.app <= 55 && pinned(data.app)) ++data.app;
    if (!packPin(data.app, *app, data)) {
        notice(L"应用信息超出支持范围");
        return;
    }
    std::wstring review = L"将「" + app->label + L"」固定到 Dock？\n\n";
    if (app->target.empty()) review += L"应用 ID　" + app->model;
    else {
        review += L"程序　" + app->target;
        if (app->source != app->target) review += L"\n来源　" + app->source;
        if (!app->args.empty()) review += L"\n参数　" + app->args;
        if (!app->workdir.empty()) review += L"\n工作目录　" + app->workdir;
    }
    review += L"\n\n请核对来源和启动参数。固定时不会启动应用。";
    dialog = true;
    const bool agreed = confirmPin(input, review);
    dialog = false;
    if (!agreed || !actionCurrent(serial)) return;
    if (builtin) { edit(0x100 + uint32_t(builtin)); return; }
    if (host.propose(data)) adding = data.app;
    else notice(L"暂时无法固定应用");
}

bool Bar::beginRestore(const IconSource& source)
{
    if (!IsIconic(source.hwnd) || reduced || !effectsAllowed() || effects.active()) return false;
    int slot = 0;
    while (slot < count() && art.tiles[slot].app != source.app) ++slot;
    RECT panel{};
    if (slot == count() || !GetWindowRect(input, &panel)) return false;
    const auto tile = screenTile(slot);
    const auto edge = art.metrics.edge;
    const auto serial = previewSerial;
    if (!SetTimer(input, effectClock, 80, nullptr)) return false;
    if (!effects.beginRestore(input, source, tile, edge, dpi)) {
        KillTimer(input, effectClock);
        return false;
    }
    // Creating the DWM popup can dispatch a nested presentation or display
    // change. A cancelled intent must not fall through to system restore.
    const MinimizeFlight intent{{effects.flightSession(), source.app, source.token, source.hwnd, source.pid},
                                slot, edge, tile, panel, true};
    if (!intent.target.session || serial != previewSerial || !effectsAllowed() ||
        !sameAnchor(intent) || !IsIconic(source.hwnd)) {
        cancelEffects();
        return false;
    }
    flight = intent;
    return true;
}

void Bar::activateWindow(uint64_t token, const PreviewSnapshot* preview, const MinimizeFlight* restore, HWND recipient)
{
    // Resolve once. The final guard runs after shell/desktop COM queries,
    // before SW_RESTORE or activation can replay a cancelled selection.
    const auto serial = previewSerial;
    bool deferred = false;
    const bool activated = catalog.activate(token, [&](const IconSource& source) {
        if (serial != previewSerial || profileBlocked || stopping || !IsWindowVisible(input) ||
            !IsWindowEnabled(input)) return false;
        if (preview && (!effectsAllowed() || behavior != 2 || !preview->accepts(serial, token, source))) return false;
        if (!restore) {
            deferred = (!recipient || recipient == source.hwnd) && beginRestore(source);
            return !deferred && serial == previewSerial && (!preview || effectsAllowed());
        }
        const auto& target = restore->target;
        return effectsAllowed() && sameAnchor(*restore) && target.app == source.app &&
               target.token == source.token && target.hwnd == source.hwnd && target.pid == source.pid &&
               IsIconic(source.hwnd);
    }, restore ? restore->target.hwnd : recipient);
    if (deferred || serial != previewSerial) return;
    nextScan = 0;
    if (activated) PostMessageW(input, afterActivation, 0, 0);
    else if (!restore) notice(preview ? L"窗口已变化，请重新选择" : L"无法切换，窗口可能已关闭");
}

void Bar::perform(Row row)
{
    if (!row.enabled || TrayOrganizer::isNotice(row)) return;
    if (profileBlocked && row.action != Action::RebindDisplay && row.action != Action::Presentation &&
        row.action != Action::Focus && row.action != Action::Quit) return;
    observeBinding(input, row.action == Action::UndoPins ?
        (adding ? BindingOutcome::Busy : BindingOutcome::Undo) : BindingOutcome::Other);
    switch (row.action) {
    case Action::Window:
        activateWindow(row.value);
        break;
    case Action::New: {
        const auto approve = [this, serial = actionEpoch] { return actionCurrent(serial); };
        const auto launched = catalog.launch(row.value, approve);
        if (!approve()) return;
        if (!launched) notice(pins.contains(row.value) ?
            L"无法启动 · 右键选择“检查并修复绑定”" : L"暂时无法启动应用");
        else if (row.value <= ARRAYSIZE(apps)) recordLaunch(launcher::builtin(row.value));
        else if (pins.contains(row.value)) recordLaunch(pins.at(row.value).source);
        nextScan = 0;
        break;
    }
    case Action::Launchpad: openLauncher(Launcher::Page::Grid); break;
    case Action::Spotlight: openLauncher(Launcher::Page::Search); break;
    case Action::Folders: openLauncher(Launcher::Page::Folders); break;
    case Action::Recents: openLauncher(Launcher::Page::Recent); break;
    case Action::Displays: toggleDisplays(); break;
    case Action::RebindDisplay: PostMessageW(input, WM_KEYDOWN, VK_F7, 0); break;
    case Action::Repair: repairPin(row.value); break;
    case Action::ChooseIcon: case Action::RestoreIcon: case Action::UndoIcon:
        editIcon(row.value, row.action); break;
    case Action::IconPack: openIconPack(); break;
    case Action::UndoPins: undoPins(); break;
    case Action::Minimize: minimize(row.value, menu.anchor); break;
    case Action::Pin: edit(0x100 + uint32_t(row.value)); break;
    case Action::DesktopCenter: PostMessageW(input, openDesktop, 0, 0); break;
    case Action::RestoreWindows: PostMessageW(input, restoreWindows, 0, 0); break;
    case Action::Settings: settings(); break;
    case Action::MaterialEditor: PostMessageW(input, WM_KEYDOWN, VK_F2, 0); break;
    case Action::UndoMaterial: PostMessageW(input, WM_KEYDOWN, VK_F3, 0); break;
    case Action::Presentation: PostMessageW(input, WM_KEYDOWN, VK_F4, 0); break;
    case Action::RetryGlass: PostMessageW(input, WM_KEYDOWN, VK_F5, 0); break;
    case Action::Tray: {
        if (trayAccess && displays.satellite()) {
            notice(trayAccess() ? L"请在主屏操作系统托盘" : L"主屏尚未就绪，请稍后重试");
            break;
        }
        if (trayAccess && !trayAccess()) {
            notice(L"尚未确认系统托盘可用，请立即恢复 Windows 任务栏");
            break;
        }
        auto rows = organizer.select(input, row.value);
        if (!rows.empty()) popup(std::move(rows), count());
        break;
    }
    case Action::Visibility: {
        auto& visibility = host.dock->visibility;
        PostMessageW(input, changeVisibility, visibility.mode() == row.value ? VG_DOCK_FLOAT : uint32_t(row.value), 0);
        break;
    }
    case Action::Apps: {
        std::vector<Row> rows{{L"从已安装应用添加…", Action::Index}, {L"选择程序或快捷方式…", Action::Browse}};
        for (uint64_t i = 1; i <= ARRAYSIZE(apps); ++i)
            rows.push_back({std::wstring(pinned(i) ? L"✓  " : L"＋  ") + apps[i - 1], Action::Pin, i});
        for (const auto& [id, app] : pins)
            rows.push_back({L"✓  " + app.label, Action::Pin, id});
        popup(std::move(rows), count());
        break;
    }
    case Action::Browse: browse(); break;
    case Action::Index: appList(); break;
    case Action::Refresh:
        startIndex(true);
        appList();
        break;
    case Action::Select:
        if (indexed && row.value < entries.size()) addPin(entries[size_t(row.value)].source);
        break;
    case Action::Running: {
        std::wstring model;
        const auto source = catalog.pinSource(row.value, &model);
        if (source.empty()) notice(L"无法直接固定，请选择程序或快捷方式");
        else addPin(source, model);
        break;
    }
    case Action::Clear: PostMessageW(input, WM_KEYDOWN, '1', 0); break;
    case Action::Frost: PostMessageW(input, WM_KEYDOWN, '2', 0); break;
    case Action::Pause: PostMessageW(input, WM_KEYDOWN, '3', 0); break;
    case Action::Quit: PostMessageW(input, WM_CLOSE, 0, 0); break;
    case Action::Focus:
        SetForegroundWindow(input);
        SetFocus(input);
        target(-1, 0);
        break;
    case Action::More: page(1); break;
    case Action::Previous: page(-1); break;
    }
}

void Bar::choose(int index, bool context, bool retry)
{
    pending.reset();
    if (!context && !retry && restoreFlight(index)) return;
    cancelEffects();
    if (profileBlocked || index < 0 || index >= count()) { settings(); return; }
    const auto serial = previewSerial;
    const auto app = art.tiles[index].app;
    std::vector<Row> rows;
    const auto item = scene.items[start + index];
    bool eligible = false;
    for (auto& window : scan()) {
        if (window.app == app && window.token == item.cycle_token && !window.active) eligible = true;
        if (window.app == app) rows.push_back({std::move(window.title), Action::Window, window.token});
    }
    if (serial != previewSerial || profileBlocked || stopping || !IsWindowVisible(input)) return;
    if (context) {
        const size_t windows = rows.size();
        for (size_t i = 0; i < windows; ++i)
            rows.push_back({L"最小化 · " + rows[i].text, Action::Minimize, rows[i].value});
    }
    if (!context && rows.size() > 1 && behavior != 1) {
        // Reordered Z-order and fast repeat clicks can precede the controller's
        // reply. Wait once for a matching snapshot, without blocking the STA.
        if (last.revision != scene.revision && !retry) {
            pending = PendingCycle{app, GetForegroundWindow(), GetTickCount64() + 800};
            return;
        }
        bool deferred = false;
        if (scene.revision == last.revision && eligible && item.app == app &&
            rows.size() == item.count && catalog.activate(item.cycle_token, [&](const IconSource& source) {
                if (serial != previewSerial || profileBlocked || stopping ||
                    !IsWindowVisible(input) || source.app != app) return false;
                deferred = beginRestore(source);
                return !deferred && serial == previewSerial;
            })) {
            nextScan = 0;
            PostMessageW(input, afterActivation, 0, 0);
            return;
        }
        if (deferred || serial != previewSerial) return;
        // Stale, ambiguous or denied activation keeps the explicit chooser.
    }
    if (retry && rows.empty()) { notice(L"窗口已关闭"); return; }
    if (!context && rows.size() == 1) return perform(rows.front());
    if (app <= ARRAYSIZE(apps) || pins.contains(app)) {
        if (!context && rows.empty()) return perform({L"", Action::New, app});
        if (context) {
            rows.push_back({L"启动应用", Action::New, app});
            if (pins.contains(app)) rows.push_back({L"检查并修复绑定…", Action::Repair, app});
            if (pinned(app)) {
                rows.push_back({L"更换图标…", Action::ChooseIcon, app});
                if (launcherPanel.pack().overrides().contains(iconKey(app)))
                    rows.push_back({L"恢复图标包或系统图标", Action::RestoreIcon, app});
            }
            rows.push_back({pinned(app) ? L"取消固定" : L"固定到 Dock", Action::Pin, app});
        }
    } else if (context && !rows.empty()) rows.push_back({L"固定到 Dock…", Action::Running, app});
    if (rows.empty()) notice(L"窗口已关闭");
    else popup(std::move(rows), index);
}

bool Bar::attentionFor(const VgDockItem& item) const
{
    auto found = alerts.find(item.app);
    if (!item.count || (item.flags & 2) || found == alerts.end()) return false;
    for (uint32_t i = 0; i < last.count; ++i)
        if (last.windows[i].app == item.app && last.windows[i].token == found->second) return true;
    return false;
}

RECT Bar::screenTile(int index) const
{
    auto rect = tileRect(index, size.cx, size.cy, dpi, art);
    MapWindowPoints(overlay, nullptr, reinterpret_cast<POINT*>(&rect), 2);
    return rect;
}

void Bar::cancelEffects()
{
    hoverApp = hoverDue = 0;
    if (tracking) observePreview(input, PreviewStep::Cancel, art.hovered);
    ++previewSerial;
    previewSession = {};
    flight.reset();
    effectDue = 0;
    KillTimer(input, effectClock);
    effects.close();
}

bool Bar::effectsAllowed() const
{
    // A satellite can observe the shared F4 request before its posted wakeup.
    return !profileBlocked && !stopping && !presenting && !dialog && !displays.requested() &&
           IsWindowEnabled(input) && IsWindowVisible(input) && !IsIconic(input) &&
           !IsWindowVisible(menu.window) && !launcherPanel.visible() && !settingsCenter.visible();
}

int Bar::previewIndex() const
{
    for (int i = 0; i < count(); ++i)
        if (art.tiles[i].app == previewSession.app) return i;
    return -1;
}

bool Bar::previewWindows(int index, bool keyboard)
{
    if (behavior != 2 || index < 0 || index >= count() || art.pressed >= 0 || effects.active() ||
        (!keyboard && !tracking) || !effectsAllowed()) return false;
    const auto app = art.tiles[index].app;
    const auto serial = ++previewSerial;
    // Shell calls may pump cancellation or a newer hover. Retain captions
    // only for the group being previewed, never in the cross-language ABI.
    const auto windows = scan();
    observePreview(input, PreviewStep::Scan, index);
    // A cancelled opening must not trigger the keyboard's fallback menu.
    if (serial != previewSerial || !effectsAllowed() || art.pressed >= 0 || index >= count() ||
        art.tiles[index].app != app || (!keyboard && (!tracking || art.hovered != index))) return true;
    return openPreview(index, previewSnapshot(serial, app, windows, catalog.iconSources(app)), keyboard);
}

bool Bar::openPreview(int index, PreviewSnapshot snapshot, bool keyboard)
{
    observePreview(input, PreviewStep::Snapshot, INT_PTR(snapshot.targets.size()));
    if (!snapshot.session || snapshot.targets.empty() ||
        !effects.preview(input, snapshot, screenTile(index), art.metrics.edge, dpi, reduced) ||
        !SetTimer(input, effectClock, 80, nullptr)) {
        cancelEffects();
        return false;
    }
    if (snapshot.session != previewSerial || !effectsAllowed()) {
        cancelEffects();
        return true;
    }
    previewSession = std::move(snapshot);
    effectDue = GetTickCount64() + 80;
    observePreview(input, PreviewStep::Shown, INT_PTR(previewSession.targets.size()));
    if (keyboard) effects.previewKey(VK_HOME);
    return true;
}

void Bar::refreshPreview(const std::vector<Window>& windows)
{
    const int index = previewIndex();
    if (index < 0 || !effectsAllowed() || !effects.previewing()) return cancelEffects();
    const auto app = previewSession.app;
    auto next = previewSnapshot(previewSerial + 1, app, windows, catalog.iconSources(app));
    // Live cards refresh their captions and accessible names in place.
    // Rebind only on identity changes or a change to a title-only slot.
    const auto& old = previewSession.targets;
    if (std::equal(old.begin(), old.end(), next.targets.begin(), next.targets.end(),
                   [](const PreviewTarget& a, const PreviewTarget& b) {
        if (a.window.token != b.window.token || a.source.has_value() != b.source.has_value()) return false;
        if (!a.source) return a.window.title == b.window.title;
        return a.source->hwnd == b.source->hwnd && a.source->pid == b.source->pid;
    })) return;
    ++previewSerial;
    openPreview(index, std::move(next), false);
}

bool Bar::sameAnchor(const MinimizeFlight& motion) const
{
    // The wave and the press inset animate independently of the *slot*. Its
    // real placement is fixed until layout(), page, DPI or screen changes.
    RECT panel{};
    return motion.slot >= 0 && motion.slot < count() && art.tiles[motion.slot].app == motion.target.app &&
           art.metrics.edge == motion.edge && GetWindowRect(input, &panel) && EqualRect(&panel, &motion.panel);
}

bool Bar::restoreFlight(int index)
{
    if (!flight || flight->slot != index) return false;
    const auto target = flight->target;
    const auto source = catalog.resolve(target.token);
    if (!flight || flight->target.session != target.session) return true;
    if (!source || source->app != target.app || source->hwnd != target.hwnd || source->pid != target.pid ||
        !effectsAllowed() || !sameAnchor(*flight)) {
        cancelEffects();
        nextScan = 0;
        return true;
    }
    if (flight->reversing) return true; // Already heading to this exact window.
    if (effects.turnBack(target.session, *source, flight->tile, flight->edge)) {
        flight->reversing = true;
    } else {
        // The user still selected this exact window, but DWM is unavailable.
        const auto intent = *flight;
        cancelEffects();
        activateWindow(target.token, nullptr, &intent);
    }
    return true;
}

void Bar::tickEffects()
{
    effectDue = GetTickCount64() + 80;
    if (!effectsAllowed() || (flight && !sameAnchor(*flight))) return cancelEffects();
    const auto ready = effects.tickMotion();
    if (effects.active()) return;
    const auto intent = flight;
    cancelEffects();
    if (!ready || !intent || !intent->reversing || ready->session != intent->target.session ||
        ready->app != intent->target.app || ready->token != intent->target.token ||
        ready->hwnd != intent->target.hwnd || ready->pid != intent->target.pid) return;
    activateWindow(ready->token, nullptr, &*intent);
}

void Bar::minimize(uint64_t token, int index)
{
    const auto serial = previewSerial;
    const auto source = catalog.resolve(token);
    if (serial != previewSerial || profileBlocked) return;
    if (!source || index < 0 || index >= count() || art.tiles[index].app != source->app) {
        notice(L"窗口已变化，请重新选择");
        return;
    }
    cancelEffects();
    const auto tile = screenTile(index);
    RECT panel{};
    if (effectsAllowed() && !reduced && GetWindowRect(input, &panel) && SetTimer(input, effectClock, 80, nullptr) &&
        effects.minimize(input, *source, tile, art.metrics.edge, dpi)) {
        if (const auto session = effects.flightSession())
            flight = MinimizeFlight{{session, source->app, source->token, source->hwnd, source->pid},
                                    index, art.metrics.edge, tile, panel};
        else cancelEffects(); // The old system path accepted the command.
        return;
    }
    cancelEffects();
    const auto fallback = previewSerial;
    const auto current = catalog.resolve(token);
    if (fallback != previewSerial || profileBlocked) return;
    if (!current || current->hwnd != source->hwnd || current->pid != source->pid ||
        IsIconic(source->hwnd) || !IsWindowEnabled(source->hwnd) ||
        !(GetWindowLongPtrW(source->hwnd, GWL_STYLE) & WS_MINIMIZEBOX) ||
        !ShowWindowAsync(source->hwnd, SW_MINIMIZE)) notice(L"窗口无法最小化");
}

std::optional<LRESULT> Bar::handle(UINT msg, WPARAM w, LPARAM l, bool interactive)
{
    if (msg == showBinding) {
        if (dialog && interactive && !stopping && !profileBlocked && IsWindowVisible(input)) revealBinding(input);
        return 0;
    }
    if (msg == WM_ENABLE && !w) {
        pending.reset();
        cancelEffects();
    }
    if (!IsWindowEnabled(input)) {
        if (msg == WM_KEYDOWN || (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST)) return 0;
        interactive = false;
    }
    if (dialog && tool.valid() && (msg == WM_KEYDOWN || (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST))) {
        if (msg == WM_KEYDOWN && w == VK_ESCAPE) { cancelActions(); notice(L"已取消"); }
        return 0;
    }
    if (shellHook && msg == shellHook) {
        if (interactive && !stopping && (w == HSHELL_FLASH || w == HSHELL_WINDOWACTIVATED ||
                                        w == HSHELL_RUDEAPPACTIVATED || w == HSHELL_WINDOWDESTROYED)) {
            if (auto source = catalog.resolve(reinterpret_cast<HWND>(l))) {
                if (w == HSHELL_FLASH) {
                    if (alerts.size() >= 128) alerts.erase(alerts.begin());
                    alerts[source->app] = source->token;
                } else alerts.erase(source->app);
                for (auto& tile : art.tiles) if (tile.app == source->app) {
                    tile.attention = w == HSHELL_FLASH && !tile.active;
                    if (IsWindowVisible(input)) draw();
                    break;
                }
            }
        }
        return 0;
    }
    if (msg == WM_TIMER && w == effectClock) {
        if (!interactive || !effectsAllowed()) cancelEffects();
        else if (effects.active() && GetTickCount64() >= effectDue) tickEffects();
        return 0;
    }
    // Frame consumption and coalescing adapted from Lume Desktop
    // 1883ecf, dock_window.cpp. A delayed message cannot restart motion.
    if (msg == frameReady) {
        clock.Consumed();
        if (!needsFrames() || !interactive || stopping || !IsWindowVisible(input) || IsIconic(input)) {
            clock.Pause();
            return 0;
        }
        const auto now = lume::platform::windows::AnimationSeconds();
        if (now - lastTick >= period * .65) advanceFrame(now);
        return 0;
    }
    // Coalesce previously posted show/page requests until release. Display
    // changes and session restrictions still cancel a drag immediately.
    if (msg == relayout && art.pressed >= 0) {
        deferredLayout = true;
        return 0;
    }
    // Explorer can restart even during a session lock. Maintain registration
    // while suppressing all user actions until the panel is available again.
    if (Tray::isShellRestart(msg)) {
        // Revoke old tickets before Shell_NotifyIcon can re-enter our pump.
        // Satellites can open the organizer without owning a tray icon.
        organizer.cancel();
        if (menu.hasTrayRows()) menu.close();
    }
    if (auto event = tray.handle(msg, w, l)) {
        if (interactive && !dialog && !stopping && event->action != Tray::Action::None) {
            if (!IsWindowVisible(input) && !SendMessageW(input, reveal, 0, 0)) return 0;
            if (event->action == Tray::Action::Menu) settings(event->point);
            else if (event->action == Tray::Action::Focus) perform({L"", Action::Focus});
        }
        return 0;
    }
    if (msg == PinDrop::ready) {
        const auto path = drop.take();
        if (path && !profileBlocked && interactive && !dialog && !stopping && IsWindowVisible(input) && !IsIconic(input)) {
            menu.close();
            if (path->empty()) notice(L"请拖入一个本地程序或快捷方式");
            else addPin(*path);
        }
        return 0;
    }
    if (msg == TrayOrganizer::ready) {
        if (interactive && !profileBlocked && !dialog && !stopping && IsWindowVisible(input) && IsWindowVisible(menu.window)) {
            auto rows = organizer.complete(w);
            if (!rows.empty()) popup(std::move(rows), count());
        }
        return 0;
    }
    if (msg == WM_DISPLAYCHANGE || msg == WM_DPICHANGED) {
        clockDisplay = nullptr;
        cancelEffects();
    }
    if (msg == WM_SETTINGCHANGE) motionPreference();
    if ((!interactive || !IsWindowVisible(input)) && msg != WM_DESTROY) return {};
    switch (msg) {
    case WindowEffects::selected: {
        // Never accept legacy zero-session posts on the snapshot entry.
        const auto serial = previewSession.session;
        if (!serial || uint64_t(l) != serial || serial != previewSerial ||
            !effectsAllowed() || behavior != 2) return 0;
        HWND recipient{};
        if (!effects.consumeSelection(w, l, &recipient)) {
            if (!effects.active()) { cancelEffects(); nextScan = 0; }
            return 0;
        }
        auto selected = std::exchange(previewSession, {});
        KillTimer(input, effectClock);
        activateWindow(w, &selected, nullptr, recipient);
        return 0;
    }
    case afterActivation:
        // Refresh after returning to the pump. A cross-thread activation
        // may only have been queued when SetForegroundWindow returned.
        if (!dialog && art.pressed < 0 && !IsWindowVisible(menu.window)) {
            scan();
            nextScan = std::min(nextScan, GetTickCount64() + 200);
        }
        return 0;
    case resumeCycle: {
        if (!pending) return 0;
        const auto request = *pending;
        pending.reset();
        if (dialog || art.pressed >= 0 || IsWindowVisible(menu.window) ||
            request.foreground != GetForegroundWindow()) return 0;
        if (GetTickCount64() > request.expires) {
            notice(L"窗口列表已变化，请重试");
            return 0;
        }
        for (int i = 0; i < count(); ++i) {
            if (art.tiles[i].app == request.app) { choose(i, false, true); break; }
        }
        return 0;
    }
    case WM_MOUSEACTIVATE:
        if (GetForegroundWindow() != input) priorForeground = GetForegroundWindow();
        break;
    case WM_ACTIVATE:
        // The standalone overlay has no owner. Activation of the input HWND
        // can move its solid fill above the icons, including on menu dismissal.
        if (LOWORD(w) != WA_INACTIVE) {
            const auto previous = reinterpret_cast<HWND>(l);
            if (previous && previous != menu.window) priorForeground = previous;
            PostMessageW(input, raiseIcons, 0, 0);
        }
        break;
    case raiseIcons:
        if (IsWindowVisible(overlay) && !IsWindowVisible(menu.window))
            SetWindowPos(overlay, aboveIcons(), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        return 0;
    case WM_DESTROY:
        cancelEffects();
        if (shellHook) DeregisterShellHookWindow(input);
        clock.Pause();
        organizer.cancel();
        stopping = true;
        icons.stop();
        drop.stop();
        tray.stop();
        break;
    case IconCache::ready:
        if (IsWindowVisible(input) && !IsIconic(input) && refreshIcons()) draw();
        return 0;
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
    case WM_MOUSEMOVE: {
        const bool entering = !tracking;
        // TME_LEAVE remains armed until the pointer leaves the client.
        // Avoid submitting the same request on every high-rate mouse sample.
        if (!tracking) {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, input, 0};
            tracking = scriptedDockMotion(input) || TrackMouseEvent(&track) != FALSE;
        }
        const auto index = hit(l);
        if (entering || index != art.hovered) {
            observePreview(input, PreviewStep::Behavior, behavior);
            observePreview(input, PreviewStep::Hit, index);
        }
        if (behavior == 2 && !presenting && (entering || index != art.hovered) && art.pressed < 0 &&
            (!effects.active() || effects.previewing())) {
            const bool switching = effects.previewing();
            cancelEffects();
            if (index >= 0 && index < count() && art.tiles[index].count) {
                const UINT delay = switching ? 130 : 330;
                hoverDue = GetTickCount64() + delay;
                hoverApp = art.tiles[index].app;
                observePreview(input, PreviewStep::Arm, INT_PTR(art.tiles[index].count));
            }
        }
        target(index, -1, layout::vertical(art.metrics.edge) ? GET_Y_LPARAM(l) : GET_X_LPARAM(l));
        return 0;
    }
    case WM_MOUSELEAVE:
        observePreview(input, PreviewStep::Leave, art.hovered);
        hoverApp = hoverDue = 0;
        tracking = false;
        pageWheel.Reset();
        target(-1, art.focused);
        return 0;
    case WM_LBUTTONDBLCLK: {
        const int index = hit(l);
        if (index < 0 || index >= count() || art.tiles[index].count < 2) return 0;
        [[fallthrough]];
    }
    case WM_LBUTTONDOWN:
        movePins.cancel();
        // Only a completed click on this same slot can request a reversal.
        if (!flight || flight->slot != hit(l)) cancelEffects();
        pending.reset();
        if (GetForegroundWindow() != input) priorForeground = GetForegroundWindow();
        layout::setPressed(art, hit(l), reduced);
        if (!scriptedDockMotion(input)) {
            if (art.pressed < 0 || art.pressed >= count() || art.tiles[art.pressed].count < 2)
                SetFocus(input);
            SetCapture(input);
        }
        target(art.pressed, -1, layout::vertical(art.metrics.edge) ? GET_Y_LPARAM(l) : GET_X_LPARAM(l));
        scheduleMotion();
        draw();
        return 0;
    case WM_LBUTTONUP: {
        const int from = art.pressed, to = hit(l);
        layout::setPressed(art, -1, reduced);
        if (GetCapture() == input) ReleaseCapture();
        target(to, -1, layout::vertical(art.metrics.edge) ? GET_Y_LPARAM(l) : GET_X_LPARAM(l));
        scheduleMotion();
        draw();
        if (from < 0 || to < 0) return 0;
        if (from == to) choose(to, false);
        else if (from < count() && to < count()) {
            const auto a = art.tiles[from].app, b = art.tiles[to].app;
            if (pinned(a) && pinned(b)) edit(0x10000 + uint32_t((a << 8) | b));
        }
        return 0;
    }
    case WM_CAPTURECHANGED: case WM_CANCELMODE:
        if (msg == WM_CANCELMODE) cancelEffects();
        if (art.pressed >= 0) {
            layout::setPressed(art, -1, reduced);
            if (GetCapture() == input) ReleaseCapture();
            scheduleMotion();
            draw();
        }
        return 0;
    case WM_RBUTTONUP: choose(hit(l), true); return 0;
    case WM_MOUSEWHEEL:
        if (const int turns = pageWheel.Add(L"dock", GET_WHEEL_DELTA_WPARAM(w)))
            page(turns < 0 ? 1 : -1);
        return 0;
    case WM_KILLFOCUS:
        movePins.cancel();
        if (effects.previewing()) cancelEffects();
        target(art.hovered, -1, pointerX);
        break;
    case WM_KEYDOWN: {
        pending.reset();
        const bool repeat = (l & (1LL << 30)) != 0;
        if (effects.previewing()) {
            const int origin = previewIndex();
            if (repeat && (w == VK_RETURN || w == VK_SPACE || w == VK_ESCAPE)) return 0;
            if (effects.previewKey(w)) {
                if (w == VK_ESCAPE) {
                    cancelEffects();
                    target(-1, origin);
                }
                return 0;
            }
            // Tab leaves the picker and continues along the Dock. Host-level
            // presentation and revocation keys are handled before Bar::handle.
            if (w != VK_TAB) return 0;
            cancelEffects();
            target(-1, origin);
        }
        if (w >= '1' && w <= '3') break;
        const int i = art.focused >= 0 ? art.focused : art.hovered;
        if (trayAccess && !repeat && w == 'M' && GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_SHIFT) < 0) {
            if (art.focused >= 0 && art.focused < count() &&
                movePins.begin(scene, start + art.focused, slots, art.metrics.edge)) notice(movePins.hint().c_str());
            else notice(L"请先聚焦可移动的固定应用");
            return 0;
        }
        if (movePins.key(scene, w, repeat, [&](uint32_t code) { edit(code); })) {
            const auto pageStart = movePins.page();
            if (pageStart != start) {
                requestedPage = pageStart;
                PostMessageW(input, relayout, 0, 0);
            }
            target(-1, movePins.index());
            if (movePins.active()) notice(movePins.hint().c_str());
            return 0;
        }
        if (!repeat && w == VK_F6) { openLauncher(Launcher::Page::Grid); return 0; }
        if (!repeat && w == 'Z' && GetKeyState(VK_CONTROL) < 0) { undoPins(); return 0; }
        if (!repeat && w == 'F' && GetKeyState(VK_CONTROL) < 0) { openLauncher(Launcher::Page::Search); return 0; }
        const bool side = layout::vertical(art.metrics.edge);
        const WPARAM previous = side ? VK_UP : VK_LEFT, next = side ? VK_DOWN : VK_RIGHT;
        const WPARAM inward = side ? (art.metrics.edge == 2 ? VK_RIGHT : VK_LEFT) :
                                      (art.metrics.edge == 1 ? VK_DOWN : VK_UP);
        if (!repeat && w == inward && previewWindows(i, true)) return 0;
        if (w == previous || w == next || w == VK_TAB) {
            const bool back = w == previous || (w == VK_TAB && GetKeyState(VK_SHIFT) < 0);
            target(-1, i < 0 ? (back ? count() : 0) : (i + count() + (back ? 0 : 2)) % (count() + 1));
        } else if (w == VK_HOME || w == VK_END) target(-1, w == VK_HOME ? 0 : count());
        else if (w == VK_NEXT || w == VK_PRIOR) page(w == VK_NEXT ? 1 : -1);
        else if (w == VK_ESCAPE) { target(-1, -1); SetFocus(nullptr); }
        else if (!repeat && (w == VK_RETURN || w == VK_SPACE || w == VK_APPS || w == inward))
            choose(i, w == VK_APPS || w == inward);
        return 0;
    }
    case Menu::dismissed:
        organizer.cancel();
        target(-1, std::min(menu.anchor, count()));
        return 0;
    case indexReady:
        if (w == indexGeneration) finishIndex();
        return 0;
    case Launcher::refreshGrid:
        if (!w && !l && !dialog && !stopping && !profileBlocked && launcherPanel.canRefreshGrid())
            startIndex(true);
        return TRUE;
    case Launcher::customizeIcon:
        if (auto item = launcherPanel.take(); item && !profileBlocked && !dialog && !stopping) {
            for (uint32_t i = 0; i < scene.count; ++i) {
                const auto app = scene.items[i].app;
                if (!item->source.empty() && iconKey(app) == item->source) {
                    editIcon(app, Action::ChooseIcon);
                    return 0;
                }
            }
            notice(L"请先将这个应用固定到 Dock");
        }
        return 0;
    case Launcher::selected:
        if (auto selected = launcherPanel.take(); selected && !profileBlocked && !dialog && !stopping)
            launchSelection(std::move(*selected));
        return 0;
    case Menu::selected:
        if (auto row = menu.take(w); row && !dialog && !stopping &&
            !launcherPanel.visible() && !settingsCenter.visible()) {
            listing = false;
            perform(std::move(*row));
        }
        return 0;
    }
    return {};
}

} // namespace vitra::dock
