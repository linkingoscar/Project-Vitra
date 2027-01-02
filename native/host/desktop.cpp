#include "desktop_chrome.h"
#include "desktop_apartment.h"
#include "desktop_prompt.h"
#include "desktop_session.h"
#include "display_probe.h"
#include "../e15/i/instance.h"
#include "../e15/i/desktop_runtime.h"
#include "host.h"
#include "material_editor.h"
#include "theme.h"
#include "lume_dock.h"
#include "bar.h"
#include "layout.h"
#include "profile_directory.h"
#include "displays.h"
#include "window_events.h"
#include "dock_fade.h"
#include "lume_dock_spring.h"

#include <windowsx.h>
#include <dbt.h>
#include <wtsapi32.h>
#include <uxtheme.h>

extern "C" uint64_t __cdecl vg_display_key(void) { return vitra::dock::displayKey(); }

namespace vitra {
namespace {

constexpr auto panelClass = L"VitraDesktopPanel";
constexpr auto visualClass = L"VitraDesktopSurface";
constexpr auto title = L"Vitra Glass";
constexpr UINT_PTR checkState = 1;
constexpr UINT_PTR refreshWindows = 2;
constexpr UINT_PTR edgeProbe = 3;
constexpr UINT statePeriod = 200;

POINT mouse(LPARAM param) { return {GET_X_LPARAM(param), GET_Y_LPARAM(param)}; }
LONG width(RECT r) { return r.right - r.left; }
LONG height(RECT r) { return r.bottom - r.top; }

bool excluded(HWND window)
{
    DWORD mode{};
    return GetWindowDisplayAffinity(window, &mode) && mode == WDA_EXCLUDEFROMCAPTURE;
}

LRESULT CALLBACK visualProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        if (GetUpdateRect(hwnd,nullptr,FALSE)) {
            SetPropW(hwnd,L"stillpaint",HANDLE(1));
            RedrawWindow(hwnd,nullptr,nullptr,RDW_VALIDATE|RDW_NOFRAME|RDW_NOINTERNALPAINT|RDW_NOERASE);
        }
        return 0;
    }
    if (msg == WM_ERASEBKGND) return 1;
    return DefWindowProcW(hwnd, msg, w, l);
}

// The input region, including its four transparent corners, is independent of
// both the composition swap chain and the draggable shadow margin.
HRGN panelRegion(const Geometry& g)
{
    const auto w = width(g.panel), h = height(g.panel);
    auto region = CreateRoundRectRgn(0, 0, w + 1, h + 1, 2 * g.radius(), 2 * g.radius());
    if (!region) return nullptr;
    const auto reach = LONG(std::ceil(atrium::CornerFor(float(w), float(h), float(g.radius())).reach));
    auto strip = CreateRectRgn(0, 0, 0, 0);
    if (!strip) return region;
    for (LONG y = 0; y < reach; ++y) {
        LONG x = 0;
        while (x < reach && g.hit({g.panel.left + x, g.panel.top + y}) == HTTRANSPARENT) ++x;
        for (LONG row : {y, h - y - 1}) {
            SetRectRgn(strip, 0, row, w, row + 1);
            CombineRgn(region, region, strip, RGN_DIFF);
            SetRectRgn(strip, x, row, w - x, row + 1);
            CombineRgn(region, region, strip, RGN_OR);
        }
    }
    DeleteObject(strip);
    return region;
}

LPCWSTR cursorFor(int hit)
{
    switch (hit) {
    case HTCAPTION: return IDC_SIZEALL;
    case HTTOP: case HTBOTTOM: return IDC_SIZENS;
    case HTLEFT: case HTRIGHT: return IDC_SIZEWE;
    case HTTOPLEFT: case HTBOTTOMRIGHT: return IDC_SIZENWSE;
    case HTTOPRIGHT: case HTBOTTOMLEFT: return IDC_SIZENESW;
    case HTCLOSE: case HTMINBUTTON: return IDC_HAND;
    default: return IDC_ARROW;
    }
}

struct Panel {
    VgHost& host;
    HWND input{}, visual{};
    HMONITOR monitor{};
    RECT screen{}, startRect{};
    POINT down{};
    SIZE current{};
    DesktopView view{};
    MaterialEditor editor;
    VgDockStyle savedStyle = VG_DOCK_STYLE_DEFAULT;
    VgDockStyle shownStyle = VG_DOCK_STYLE_DEFAULT;
    std::optional<VgCmd> beforeEdit;
    uint32_t finishing{};
    const dock::Displays::Screens displaySource{scriptedDisplays()};
    dock::Displays displays{displaySource};
    std::unique_ptr<dock::Bar> bar;
    std::unique_ptr<e15::DesktopRuntime> desktop;
    unsigned satellitesReady{};
    dock::WindowEvents events;
    dock::VisibilityFade fade;
    LONG groupRound{};
    std::wstring groupStatus;
    bool refreshGroupCaption{};
    ULONGLONG rescanAt{}, profileCheckAt{};
    bool choosingBinding{};
    WPARAM refreshPending{};
    ULONGLONG nextCheck{};
    std::unique_ptr<DesktopSession> session;
    std::optional<ULONGLONG> stoppingSince;
    const wchar_t* retiredStatus{};
    bool stopOverdue{};
    std::optional<VgCmd> restarting;
    UINT_PTR epoch{1};
    uint64_t awaiting{}, quiescing{};
    int drag{HTTRANSPARENT};
    bool registered{}, closing{}, prompting{}, locked{}, disconnected{}, asleep{}, full{}, live{};
    bool manual{}, hidden{}, demo{}, tucked{}, revealing{};
    bool captureFault{};
    // A grant is scoped to this panel, process and monitor. It is never a
    // capture handle. Each resume goes through the ordinary controller and
    // arms a new cancellation event after the old worker has finished.
    enum class Stop { Revoke, Retract, Fullscreen, Device };
    CaptureGrant grant{CaptureGrant::Denied};
    HMONITOR grantedDisplay{};
    bool pendingResume{}, deviceRetried{};
    UINT_PTR resumeEpoch{};
    uint64_t movingToEdge{};
    ULONGLONG keepVisibleUntil{GetTickCount64() + 2000};
    const wchar_t* status = L"纯色 · 采集已关闭";

    bool suspended() const { return locked || disconnected || asleep; }
    bool restricted() const { return suspended() || full || hidden || closing; }
    bool blocked() const { return restricted() || tucked; }

    void stopDrag()
    {
        drag = HTTRANSPARENT;
        if (GetCapture() == input) ReleaseCapture();
    }

    POINT relative(POINT point) const
    {
        return {point.x - screen.left, point.y - screen.top};
    }

    POINT pointer(LPARAM l) const
    {
        POINT p = mouse(l);
        ClientToScreen(input, &p);
        return relative(p);
    }

    int hit(POINT p) const
    {
        const auto& g = view.geometry;
        const float dx = (g.panel.right - p.x) / g.scale, dy = (p.y - g.panel.top) / g.scale;
        if (std::hypot(dx - 29.f, dy - 27.f) <= 13) return HTCLOSE;
        if (live && std::hypot(dx - 60.f, dy - 27.f) <= 13) return HTMINBUTTON;
        return g.hit(p);
    }

    DesktopView renderView() const
    {
        // The render thread receives resolved values. Never write theme
        // overrides back into Rust's user material or read UI colors there.
        auto next = view;
        if (bar) next.params.tint_rgb = theme::glassTint(next.params.tint_rgb);
        return next;
    }

    bool updateTheme(bool systemChange = false)
    {
        const auto mode = bar ? shownStyle.theme : 2u;
        if (!systemChange && theme::mode() == mode) return false;
        theme::select(mode);
        if (editor.visible()) editor.refreshTheme();
        InvalidateRect(input, nullptr, FALSE);
        return true;
    }

    bool place()
    {
        auto& g = view.geometry;
        const auto p = g.panel;
        const auto r = surfaceBounds(g);
        const bool resized = current.cx != width(p) || current.cy != height(p);
        current = {width(p), height(p)};
        constexpr UINT flags = SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER;
        if (!SetWindowPos(input, nullptr, p.left + screen.left, p.top + screen.top, current.cx, current.cy, flags))
            return false;
        if (resized) {
            auto region = panelRegion(g);
            if (!region) return false;
            if (!SetWindowRgn(input, region, TRUE)) {
                DeleteObject(region);
                return false;
            }
        }
        if (visual && !SetWindowPos(visual, nullptr, r.left + screen.left, r.top + screen.top, width(r), height(r), IsWindowVisible(visual)?flags:flags | SWP_NOREDRAW))
            return false;
        if (bar && IsWindowVisible(input) && !blocked() && !bar->show()) return false;
        if (session && !session->cancelled()) session->submit(renderView());
        if (!live && resized) InvalidateRect(input, nullptr, FALSE);
        return true;
    }

    bool layout()
    {
        stopDrag();
        monitor = bar ? displays.screen() : MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO info{sizeof(info)};
        if (!monitor || !GetMonitorInfoW(monitor, &info)) return false;
        screen = info.rcMonitor;
        OffsetRect(&info.rcWork, -screen.left, -screen.top);
        if (IsRectEmpty(&info.rcWork)) return false;
        const float dpi = GetDpiForWindow(input) / 96.f;
        if (bar) bar->layout(view.geometry, info.rcWork, dpi);
        else view.geometry.layoutArea(info.rcWork, dpi);
        if (view.params.size) view.geometry.radiusDip = view.params.radius;
        view.geometry.workScale = dpi;
        current = {};
        return place();
    }

    void restoreAffinity()
    {
        if (visual) SetWindowDisplayAffinity(visual, WDA_NONE);
        if (bar) bar->protect(WDA_NONE);
        SetWindowDisplayAffinity(input, WDA_NONE);
    }

    uint32_t restrictions() const
    {
        return (manual ? VG_MANUAL : 0) | (locked || disconnected ? VG_LOCKED : 0) | (asleep ? VG_SLEEP : 0) |
               (full ? VG_FULLSCREEN : 0) | (demo ? VG_PRESENTATION : 0) |
               (!visual || !registered ? VG_DISPLAY : 0);
    }

    void publish(uint32_t reason = 0, HRESULT hr = S_OK)
    {
        const uint32_t state = blocked() ? VG_HIDDEN : session && session->cancelled() ? VG_STOPPING :
                               live ? VG_LIVE : session ? VG_STARTING : VG_SOLID;
        host.publish(epoch, state, restrictions(), reason, hr);
    }

    void settle()
    {
        if (!session && quiescing)
            host.complete(std::exchange(quiescing, 0), VG_QUIESCED);
    }

    // Only the owning UI can close this interval, after the worker joins
    // and the visual is hidden. Repeated requests keep the first deadline.
    i9::CaptureState captureState() const
    {
        if (stoppingSince)
            return i9::freshHeartbeat(GetTickCount64(), *stoppingSince) ?
                i9::CaptureState::Stopping : i9::CaptureState::Unconfirmed;
        if (session && session->cancelled()) return i9::CaptureState::Stopping;
        return session ? i9::CaptureState::Active : i9::CaptureState::Stopped;
    }

    void retirementStatus()
    {
        if (!stoppingSince || closing) return;
        if (visual && IsWindowVisible(visual)) ShowWindow(visual, SW_HIDE);
        if (!session && (!visual || !IsWindowVisible(visual))) {
            stoppingSince.reset();
            status = retiredStatus;
        } else {
            if (stopOverdue || captureState() != i9::CaptureState::Unconfirmed) return;
            stopOverdue = true;
            if (restarting) {
                pause(L"重建已取消 · 请按 F5 重试", VG_DEVICE, DXGI_ERROR_WAIT_TIMEOUT);
                return;
            }
            status = L"停采超时 · 未确认";
        }
        wchar_t caption[128]{};
        swprintf_s(caption, L"%ls · %ls", bar ? L"Vitra Dock" : title, status);
        SetWindowTextW(input, caption);
        refreshGroupCaption = !groupStatus.empty();
        if (bar) bar->status(false, false, status);
        InvalidateRect(input, nullptr, FALSE);
    }

    void pause(const wchar_t* reason, uint32_t code = VG_REVOKED, HRESULT hr = S_OK,
               Stop stop = Stop::Revoke)
    {
        if (input && bar) {
            SetPropW(input, L"stopcode",HANDLE(UINT_PTR(code)));
            SetPropW(input, L"stophr",HANDLE(UINT_PTR(unsigned(hr))));
            SetPropW(input, L"stopflags",HANDLE(UINT_PTR(1+2*excluded(input)+4*excluded(visual)+8*bar->excluded()+16*(desktop && desktop->excluded()))));
            SetPropW(input, L"stoptime",HANDLE(UINT_PTR(GetTickCount64())));
        }
        const bool authorized = grant == CaptureGrant::Session ||
            (grant == CaptureGrant::Reveal && stop == Stop::Retract);
        pendingResume = authorized && stop != Stop::Revoke && bar && !demo && !suspended() &&
            !hidden && !closing && grantedDisplay == monitor &&
            ((live && session && !manual) || pendingResume || resumeEpoch == epoch);
        if (!pendingResume) {
            grant = CaptureGrant::Denied;
            grantedDisplay = nullptr;
        }
        resumeEpoch = movingToEdge = 0;
        ++epoch;
        manual = true;
        restarting.reset();
        if (demo && !closing) reason = L"演示模式 · 纯色";
        if (session || stoppingSince) {
            if (!stoppingSince) {
                stoppingSince = GetTickCount64();
                stopOverdue = false;
            }
            retiredStatus = reason;
            reason = stopOverdue ? L"停采超时 · 未确认" : L"正在停止采集";
        }
        status = reason;
        captureFault = FAILED(hr) && !demo;
        if (session) session->cancel();
        if (desktop && stop != Stop::Retract) desktop->invalidate();
        if (bar) bar->cancelActions();
        finishing = 0;
        editor.close();
        if (visual) ShowWindow(visual, SW_HIDE);
        live = false;
        if (bar) {
            fade = {};
            bar->visibilityFrames(false);
            KillTimer(input, edgeProbe);
            if (tucked && !restricted()) SetTimer(input, edgeProbe, 32, nullptr);
        }
        // A lock or explicit stop can preempt any preview or pending receipt.
        // Keep the solid Dock at its committed size and position.
        const bool restoreShape = beforeEdit && beforeEdit->size &&
                                  beforeEdit->radius != view.geometry.radiusDip;
        if (beforeEdit) {
            view.params = *beforeEdit;
            view.material = view.params.preset == VG_FROST ? Material::Frost : Material::Clear;
            beforeEdit.reset();
        }
        shownStyle = savedStyle;
        const bool restyle = !closing && updateTheme();
        if (bar && (bar->setStyle(savedStyle) || restoreShape || restyle) && !closing) layout();
        if (!bar && restoreShape && !closing) {
            view.geometry.radiusDip = view.params.radius;
            current = {};
            place();
        }
        stopDrag();
        if (prompting) {
            const auto popup = GetLastActivePopup(input);
            if (popup && popup != input && GetWindow(popup, GW_OWNER) == input)
                PostMessageW(popup, WM_COMMAND, IDNO, 0);
        }
        wchar_t caption[96]{};
        swprintf_s(caption, L"%ls · %ls", bar ? L"Vitra Dock" : title, reason);
        SetWindowTextW(input, caption);
        refreshGroupCaption = !groupStatus.empty();
        SetLayeredWindowAttributes(input, 0, 255, LWA_ALPHA);
        InvalidateRect(input, nullptr, FALSE);
        if (blocked()) ShowWindow(input, SW_HIDE);
        if (bar) {
            if (blocked() || IsIconic(input)) bar->hide(tucked && !restricted());
            bar->setOpacity(255);
            bar->status(false, false, reason);
        }
        publish(code, hr);
        if (awaiting)
            host.complete(std::exchange(awaiting, 0), FAILED(hr) ? VG_FAULT : VG_REJECTED, code, hr);
        settle();
    }

    void request(Material material)
    {
        if (bar) bar->cancelActions();
        if (bar && displays.isolated()) {
            bar->notice(L"屏幕配置已隔离 · 请在主 Dock 按 F7 核对");
            return;
        }
        // A material key on the standalone panel may follow right-click
        // immediately. The controller keeps the new intent in Changing
        // until the worker joins. It is not consent or a resumed grant.
        if (!blocked() && !prompting && !demo && (!stoppingSince || (!bar && !stopOverdue)) &&
            !displays.stopPending() && !editor.visible() && !finishing &&
            !IsIconic(input) && IsWindowVisible(input))
            host.intent(material == Material::Clear ? VG_WANT_CLEAR : VG_WANT_FROST);
    }

    void resumeIfReady()
    {
        if (!pendingResume || session || stoppingSince || displays.stopPending() || blocked() || demo || prompting || host.closing() ||
            (bar && displays.isolated()) ||
            !registered || !visual || !IsWindowVisible(input) || IsIconic(input) ||
            editor.visible() || finishing || dock::primaryFullscreen(input, monitor)) return;
        pendingResume = false;
        if (grantedDisplay != monitor) {
            grant = CaptureGrant::Denied;
            return;
        }
        resumeEpoch = epoch;
        request(view.material);
    }

    // A request can arrive and the entire protected interval can end
    // between two state checks. Never defer that focus until after release.
    void discardActivation()
    {
        if (!bar) return;
        const auto wake = e15::consumeActivation();
        if (wake == e15::Wake::Fresh) observeActivation(input, ActivationResult::Protected);
        if (wake == e15::Wake::Expired) observeActivation(input, ActivationResult::Expired);
    }

    void presentation(bool enabled)
    {
        demo = enabled;
        discardActivation();
        if (bar) displays.present(enabled);
        if (bar) bar->presentation(demo);
        // Revoke locally first. The epoch and VG_PRESENTATION blocker invalidate
        // queued work, including any consent response from a nested dialog.
        pause(enabled ? L"演示模式 · 按 F4 退出" : L"已退出演示 · 按 F5 重试玻璃");
        if (!restricted() && tucked) revealDock();
    }

    void syncPresentation()
    {
        if (!bar || closing) return;
        if (displays.presentationRequested()) presentation(true);
        const auto request = displays.requested();
        if (request > 0 && (!demo || groupRound != request)) {
            groupRound = request;
            presentation(true);
        } else if (!request && groupRound) {
            // Only explicit release by the coordinator exits a group session.
            // The previous grant is never restored.
            groupRound = 0;
            presentation(false);
        }
        // Only a joined worker, hidden surface and revoked grant can settle
        // this round. A normal edge hide can still own its reveal grant.
        const bool joined = !session && !prompting && !live && !restarting && !awaiting &&
            !pendingResume && !resumeEpoch && !movingToEdge && !grantedDisplay &&
            grant == CaptureGrant::Denied && (!visual || !IsWindowVisible(visual));
        const bool stopped = demo && joined;
        if (displays.satellite()) {
            displays.heartbeat();
            LONG receipt{};
            if (stopped && request > 0) {
                receipt = displaySource ? scriptedReceipt(input, request) : request;
                displays.acknowledge(receipt);
            }
            if (displaySource) observePresentation(input, epoch, live, joined, request, receipt, 0, 0, 0);
            return;
        }
        const auto report = displays.poll(joined, !suspended());
        satellitesReady = report.ready;
        if (displaySource || desktop)
            observePresentation(input, epoch, live, joined, 0, 0, report.ready, report.stopped, report.total);
        const auto next = report.text();
        if (next == groupStatus && !refreshGroupCaption) return;
        refreshGroupCaption = false;
        const auto previous = L"Vitra Dock · " + groupStatus;
        groupStatus = next;
        bar->groupStatus(groupStatus);
        if (!next.empty()) SetWindowTextW(input, (L"Vitra Dock · " + next).c_str());
        else if (!live && !session) {
            wchar_t caption[256]{};
            GetWindowTextW(input, caption, ARRAYSIZE(caption));
            if (previous == caption) SetWindowTextW(input, L"Vitra Dock · 纯色");
        }
    }

    void setMaterial(const VgCmd& cmd, bool relayout = false)
    {
        view.params = cmd;
        view.material = cmd.preset == VG_CLEAR ? Material::Clear : Material::Frost;
        if (bar && cmd.op != VG_PREVIEW) bar->status(live, view.material == Material::Frost);
        if (relayout) {
            if (!layout()) pause(L"显示设置不可用", VG_DEVICE, E_FAIL);
        } else if (view.geometry.radiusDip != view.params.radius) {
            view.geometry.radiusDip = view.params.radius;
            current = {};
            if (!place()) pause(L"显示设置不可用", VG_DEVICE, E_FAIL);
        } else if (session && !session->cancelled()) {
            session->submit(renderView());
        }
    }

    bool canEdit() const
    {
        return !blocked() && !prompting && !(restrictions() & ~VG_MANUAL) && !awaiting && !finishing &&
               ((live && session && !session->cancelled()) || (bar && !session && !live)) &&
               !IsIconic(input) && IsWindowVisible(input);
    }

    void edit(uint32_t action, uint32_t visibility = 0)
    {
        if (!canEdit()) {
            if (action == VG_EDIT_CANCEL && !beforeEdit && !finishing) editor.close();
            return;
        }
        const bool shortcut = action == VG_EDIT_UNDO || action == VG_EDIT_VISIBILITY;
        auto values = shortcut ? view.params : editor.value();
        if (!values.size) {
            const auto fallback = host.defaults(VG_CLEAR);
            if (!fallback) return;
            values = *fallback;
        }
        auto style = shortcut ? savedStyle : editor.styleValue();
        if (action == VG_EDIT_VISIBILITY) style.visibility = visibility;
        if (!host.editMaterial(action, values, bar ? &style : nullptr)) {
            if (action == VG_EDIT_APPLY) editor.finish(false);
            if (action == VG_EDIT_CANCEL && !beforeEdit) editor.close();
            return;
        }
        if (!beforeEdit) beforeEdit = view.params;
        if (action != VG_EDIT_PREVIEW) finishing = action;
        if (action == VG_EDIT_CANCEL) editor.close();
    }

    void editKey(WPARAM key, bool preferDock = false)
    {
        if (!canEdit()) {
            if (bar && !blocked() && (!visual || !registered)) bar->notice(L"窗口保护不可用，无法打开设置");
            return;
        }
        const auto defaults = host.defaults(view.params.preset);
        if (!defaults) return;
        if (key == VK_F3) {
            if (!editor.visible()) edit(VG_EDIT_UNDO);
            return;
        }
        const auto& initial = view.params.size ? view.params : *defaults;
        if (!editor.open(input, initial, *defaults, bar ? &savedStyle : nullptr, live, preferDock)) {
            if (bar) bar->notice(L"无法安全显示琉境设置");
            else MessageBeep(MB_ICONWARNING);
        } else if (captureFault && !live) {
            editor.setStatus(status);
        }
    }

    void begin(const VgCmd& cmd)
    {
        if (bar) {
            bar->cancelActions();
            if (choosingBinding || !verifyDisplayScope()) {
                host.complete(cmd.seq, VG_REJECTED, VG_DENIED);
                bar->notice(L"屏幕配置已隔离 · 请在主 Dock 按 F7 核对");
                return;
            }
        }
        const bool resume = std::exchange(resumeEpoch, 0) == epoch && cmd.epoch == epoch &&
            (grant == CaptureGrant::Session || grant == CaptureGrant::Reveal) &&
            grantedDisplay == monitor && cmd.preset == view.params.preset;
        const auto authorizedDisplay = monitor;
        const auto generation = ++epoch;
        awaiting = cmd.seq;
        prompting = true;
        const auto consent = resume ? grant : confirmCapture(input);
        prompting = false;
        // A nested message loop may have processed revocation or shutdown.
        if (generation != epoch || closing || host.closing()) return;
        if (consent == CaptureGrant::Denied || blocked() || demo || stoppingSince || displays.stopPending() ||
            (bar && displays.isolated()) || scriptedFullscreen(input) ||
            dock::primaryFullscreen(input, monitor, true) || IsIconic(input) || !IsWindowVisible(input)) {
            pause(L"纯色 · 采集已关闭", VG_DENIED);
            return;
        }
        // Re-read monitor bounds, DPI and work area before a user-requested
        // recovery. Never reuse the previous frame, GPU or source.
        if (!layout() || monitor != authorizedDisplay || MonitorFromWindow(input, MONITOR_DEFAULTTONULL) != monitor) {
            pause(L"显示器已变化 · 按 F5 重试", VG_DEVICE, E_FAIL);
            return;
        }
        if (generation != epoch || closing || host.closing()) return;
        grant = consent;
        grantedDisplay = monitor;
        if (!resume) deviceRetried = false;
        openSource(cmd);
    }

    void openSource(const VgCmd& cmd)
    {
        if (stoppingSince || displays.stopPending()) {
            pause(L"采集已暂停");
            return;
        }
        // A modal permission prompt or a deferred device restart can outlive
        // the profile that requested capture. Check again before arming it.
        if (!verifyDisplayScope()) {
            restoreAffinity();
            if (awaiting) pause(L"屏幕配置已变化 · 请重启 Dock 重新核对");
            return;
        }
        const bool base = SetWindowDisplayAffinity(input, WDA_EXCLUDEFROMCAPTURE) &&
            SetWindowDisplayAffinity(visual, WDA_EXCLUDEFROMCAPTURE) && excluded(input) && excluded(visual);
        if (!base || (desktop && !desktop->excluded()) ||
            (bar && (!bar->protect(WDA_EXCLUDEFROMCAPTURE) || !bar->excluded()))) {
            const auto error = GetLastError();
            restoreAffinity();
            pause(base ? L"无法排除图标或菜单" : L"无法排除自身窗口",
                  VG_EXCLUSION, error ? HRESULT_FROM_WIN32(error) : E_FAIL);
            return;
        }
        try {
            const SIZE size{width(screen), height(screen)};
            auto cancellation = host.arm(cmd.seq);
            if (!cancellation) {
                restoreAffinity();
                pause(L"采集已暂停");
                return;
            }
            manual = false;
            captureFault = false;
            setMaterial(cmd);
            if (manual) { restoreAffinity(); return; }
            session = std::make_unique<DesktopSession>(input, visual, monitor, size, renderView(), epoch,
                                                       cancellation, bar ? &displays : nullptr);
            status = L"等待桌面首帧";
            SetWindowTextW(input, bar ? L"Vitra Dock · 等待首帧" : L"Vitra Glass · 等待首帧");
            InvalidateRect(input, nullptr, FALSE);
            publish();
        } catch (...) {
            const auto error = winrt::to_hresult();
            restoreAffinity();
            pause(L"采集启动失败", VG_DEVICE, error);
        }
    }

    void dispatch()
    {
        if (closing) return;
        if (host.closing()) {
            SendMessageW(input, WM_CLOSE, 0, 0);
            return;
        }
        // Consume the receipt first so that any saved style it acknowledges
        // is already published before the UI reads the style queue.
        const auto result = host.takeMaterialResult();
        if (bar) {
            if (auto style = host.takeStyle()) {
                shownStyle = savedStyle = *style;
                const bool changed = updateTheme();
                if ((bar->setStyle(savedStyle) || changed) && !blocked()) layout();
                if (!session) observeStyle(input, shownStyle.icon_dip);
            }
        }
        if (result) {
            const auto action = std::exchange(finishing, 0u);
            if (!*result && beforeEdit) {
                // Also cover a terminal rejection before the compensating
                // command could enter the queue. Never re-arm a stopped source.
                shownStyle = savedStyle;
                const bool recolor = updateTheme();
                const bool reshape = bar && bar->setStyle(savedStyle);
                if (live && session && !session->cancelled() && beforeEdit->size) {
                    auto original = *beforeEdit;
                    original.seq = view.params.seq;
                    setMaterial(original, recolor || reshape);
                } else if (bar && !blocked() && (recolor || reshape)) {
                    layout();
                    observeStyle(input, shownStyle.icon_dip);
                }
            }
            beforeEdit.reset();
            if (*result && bar) observeSavedVisibility(input, savedStyle.visibility);
            if (action == VG_EDIT_VISIBILITY && bar) {
                bar->notice(!*result ? L"保存失败，已恢复原设置" :
                    savedStyle.visibility ? L"移到停靠边唤回 · 收起即停采" : L"保持显示");
            }
            if (action == VG_EDIT_APPLY) editor.finish(*result);
            if (action == VG_EDIT_UNDO) {
                if (bar) bar->notice(*result ? L"已撤销上次应用" : L"无法撤销，请检查配置或应用记录");
                else if (!*result) MessageBeep(MB_ICONWARNING);
            }
        }
        std::optional<VgDockStyle> style;
        const auto next = host.next(&style);
        if (!next) return;
        auto cmd = *next;
        if (cmd.op != VG_INHIBIT && cmd.epoch != epoch) {
            host.complete(cmd.seq, VG_REJECTED, VG_STALE);
            return;
        }
        if (cmd.op == VG_INHIBIT || (cmd.op == VG_SYNC &&
            (!(cmd.flags & VG_ALLOW) || (cmd.flags & (VG_PAUSE | VG_DEMO | VG_HIDE))))) {
            quiescing = cmd.seq;
            if (cmd.op == VG_SYNC) {
                hidden = (cmd.flags & VG_HIDE) != 0;
                if (cmd.flags & VG_DEMO) {
                    demo = true;
                    if (bar) bar->presentation(true);
                    if (bar) displays.present(true);
                }
            }
            pause(L"纯色 · 已停止采集");
            if (!blocked()) ShowWindow(input, SW_SHOWNOACTIVATE);
            return;
        }
        if (cmd.op == VG_SYNC && (cmd.flags & VG_RESUME) && !demo && !session && !suspended() && !full && !tucked) {
            hidden = false;
            if (!IsWindowVisible(input)) ShowWindow(input, SW_SHOWNOACTIVATE);
        }
        if (blocked() || demo || prompting || (session && session->cancelled())) {
            host.complete(cmd.seq, VG_REJECTED, VG_REVOKED);
            return;
        }
        if (!session && cmd.op == VG_SYNC && (cmd.flags & VG_RESUME) && visual && registered) {
            begin(cmd);
            return;
        }
        if (cmd.op == VG_SYNC && !session) {
            host.complete(cmd.seq, VG_REJECTED, VG_DENIED);
            return;
        }
        if (cmd.op == VG_RETRY) {
            // Rebuild only inside a currently authorized session. Any pause
            // invalidates the deferred restart before the old worker exits.
            if (!live || !session || !session->ready() || manual) {
                host.complete(cmd.seq, VG_REJECTED, VG_REVOKED);
                return;
            }
            awaiting = cmd.seq;
            restarting = view.params;
            restarting->seq = cmd.seq;
            restarting->epoch = ++epoch;
            stoppingSince = GetTickCount64();
            stopOverdue = false;
            retiredStatus = L"重建已取消 · 请按 F5 重试";
            session->cancel();
            ShowWindow(visual, SW_HIDE);
            live = false;
            SetLayeredWindowAttributes(input, 0, 255, LWA_ALPHA);
            status = L"正在重建采集会话";
            if (bar) bar->status(false, false, status);
            InvalidateRect(input, nullptr, FALSE);
            publish();
            return;
        }
        if (session && cmd.op != VG_PREVIEW) awaiting = cmd.seq;
        bool relayout = false;
        if (bar && style) {
            if (live && session && shownStyle.edge != style->edge) {
                movingToEdge = cmd.seq;
                ShowWindow(visual, SW_HIDE);
                SetLayeredWindowAttributes(input, 0, 255, LWA_ALPHA);
            } else if (movingToEdge) {
                movingToEdge = cmd.seq;
            }
            shownStyle = *style;
            const bool recolor = updateTheme();
            relayout = bar->setStyle(*style, cmd.op == VG_PREVIEW) || recolor;
        }
        if (bar && !live && !session && style) {
            // No capture privileges or glass preset changes in solid mode.
            if (relayout && !layout()) {
                shownStyle = savedStyle;
                updateTheme();
                bar->setStyle(savedStyle);
                if (!layout()) pause(L"显示设置不可用", VG_DEVICE, E_FAIL);
                host.complete(cmd.seq, VG_REJECTED, VG_DEVICE, E_FAIL);
                return;
            }
            observeStyle(input, shownStyle.icon_dip);
        } else {
            setMaterial(cmd, relayout);
        }
        if (!session && cmd.op != VG_PREVIEW) host.complete(cmd.seq, VG_APPLIED);
    }

    void reconcile()
    {
        if (!session) return;
        if (session->done()) {
            const auto error = session->error();
            if (restarting && stoppingSince && i9::freshHeartbeat(GetTickCount64(), *stoppingSince) &&
                SUCCEEDED(error) && !manual && !blocked() && !host.closing() &&
                restarting->epoch == epoch && IsWindowVisible(input) && !IsIconic(input) &&
                !displays.stopPending() && !dock::primaryFullscreen(input, monitor, true) && excluded(input) && excluded(visual)) {
                session.reset();
                stoppingSince.reset();
                const auto cmd = *restarting;
                restarting.reset();
                openSource(cmd);
                return;
            }
            if (FAILED(error) && !closing) {
                const bool rebuild = !deviceRetried && grant == CaptureGrant::Session &&
                    (error == DXGI_ERROR_DEVICE_REMOVED || error == DXGI_ERROR_DEVICE_RESET ||
                     error == DXGI_ERROR_DEVICE_HUNG);
                if (rebuild) deviceRetried = true;
                pause(error == DXGI_ERROR_ACCESS_LOST ? L"桌面采集已中断" :
                      error == E_ACCESSDENIED ? L"系统拒绝采集" :
                      error == E_NOTIMPL ? L"系统不支持采集" : L"采集或图形设备不可用 · 按 F5 重试",
                      VG_DEVICE, error, rebuild ? Stop::Device : Stop::Revoke);
            } else if (live || awaiting) {
                pause(L"采集已暂停");
            }
            session.reset();
            restoreAffinity();
            retirementStatus();
            if (closing) {
                DestroyWindow(input);
                return;
            }
            InvalidateRect(input, nullptr, FALSE);
            publish(FAILED(error) ? VG_DEVICE : 0, error);
            settle();
            resumeIfReady();
            return;
        }
        if (session->cancelled() || blocked()) return;
        if (IsIconic(input) || !IsWindowVisible(input) || (live && !movingToEdge && !IsWindowVisible(visual))) {
            pause(L"面板已隐藏 · 采集停止");
        } else if (!excluded(input) || !excluded(visual) || (bar && !bar->excluded()) ||
                   (desktop && !desktop->excluded()) || (editor.visible() && !editor.excluded())) {
            pause(L"窗口排除已失效", VG_EXCLUSION, E_ACCESSDENIED);
        } else if (session->timedOut(GetTickCount64())) {
            pause(L"采集或呈现超时", VG_DEVICE, DXGI_ERROR_WAIT_TIMEOUT);
        } else if ((!live && session->ready()) || (movingToEdge && movingToEdge == session->presentedSeq())) {
            movingToEdge = 0;
            // Alpha 1 keeps hit testing active. The visual above it is fully click-through.
            if (!SetLayeredWindowAttributes(input, 0, 1, LWA_ALPHA) ||
                (bar && !SetLayeredWindowAttributes(visual, 0, fade.alpha(), LWA_ALPHA))) {
                pause(L"窗口合成不可用", VG_DEVICE, E_FAIL);
                return;
            }
            if (session->cancelled()) {
                pause(L"采集已暂停");
                return;
            }
            if (!SetWindowPos(visual, HWND_TOPMOST, 0, 0, 0, 0,
                              SWP_SHOWWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE)) {
                pause(L"窗口合成不可用", VG_DEVICE, E_FAIL);
                return;
            }
            if (session->cancelled()) {
                pause(L"采集已暂停");
                return;
            }
            live = true;
            if (bar) {
                bar->status(true, view.material == Material::Frost);
                if (!bar->show()) {
                    pause(L"图标层不可用", VG_DEVICE, E_FAIL);
                    return;
                }
            }
            SetWindowTextW(input, bar ? L"Vitra Dock · 正在采集" : L"Vitra Glass · 正在采集");
            publish();
        }
        if (live && session->presentedSeq() == view.params.seq) {
            observeMaterial(input, view.params.transparency);
            if (bar) observeStyle(input, shownStyle.icon_dip);
        }
        if (live && awaiting && session->presentedSeq() == awaiting) {
            host.complete(std::exchange(awaiting, 0), VG_APPLIED);
        }
    }

    void restrict(bool& condition, bool value)
    {
        if (condition == value) return;
        condition = value;
        discardActivation();
        if (value) {
            if (bar) host.activity(VG_DOCK_BLOCKED);
            tucked = false;
            pause(L"采集已暂停", VG_REVOKED, S_OK, &condition == &full ? Stop::Fullscreen : Stop::Revoke);
        }
        else {
            ++epoch;
            // A fullscreen app may have moved into the foreground while the
            // session was locked, disconnected or asleep. Never flash over it.
            if (&condition != &full && !suspended() && !closing)
                full = dock::primaryFullscreen(input, monitor, true);
            if (&condition != &full && !suspended() && bar)
                rescanAt = GetTickCount64() + 750;
            if (!blocked()) {
                keepVisibleUntil = GetTickCount64() + 2000;
                if (!layout()) { pause(L"显示设置不可用"); return; }
                ShowWindow(input, SW_SHOWNOACTIVATE);
            }
            publish();
            resumeIfReady();
        }
    }

    void paint()
    {
        PAINTSTRUCT ps{};
        HDC target = BeginPaint(input, &ps);
        if (current.cx && current.cy) {
            RECT rect{0, 0, current.cx, current.cy};
            HDC buffer{};
            auto paintBuffer = BeginBufferedPaint(target, &rect, BPBF_COMPATIBLEBITMAP, nullptr, &buffer);
            auto dc = paintBuffer ? buffer : target;
            if (bar) {
                SetDCBrushColor(dc, theme::colors().panel);
                FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            } else {
                paintDesktopSolid(dc, current.cx, current.cy, view.geometry.scale,
                                  view.geometry.radius(), status, registered && visual && !session);
            }
            if (paintBuffer) EndBufferedPaint(paintBuffer, TRUE);
        }
        EndPaint(input, &ps);
    }

    void key(WPARAM key)
    {
        auto& g = view.geometry;
        if (key == VK_ESCAPE) PostMessageW(input, WM_CLOSE, 0, 0);
        else if (key == '3' || key == VK_SPACE) pause(L"纯色 · 已停止采集");
        else if (key == '1' || key == '2') request(key == '1' ? Material::Clear : Material::Frost);
        else {
            if (key == 'R' || key == VK_HOME) g.reset();
            else if (key >= VK_LEFT && key <= VK_DOWN) {
                const auto step = std::lround(10 * g.scale);
                const int x = key == VK_LEFT ? -step : key == VK_RIGHT ? step : 0;
                const int y = key == VK_UP ? -step : key == VK_DOWN ? step : 0;
                g.drag(g.panel, GetKeyState(VK_SHIFT) < 0 ? HTBOTTOMRIGHT : HTCAPTION, x, y);
            } else if (key == VK_OEM_PLUS || key == VK_ADD || key == VK_OEM_MINUS || key == VK_SUBTRACT) {
                const auto r = g.panel;
                g.zoom({r.left + width(r) / 2, r.top + height(r) / 2},
                       key == VK_OEM_PLUS || key == VK_ADD ? 1.1f : 1 / 1.1f);
            } else return;
            place();
        }
    }

    void listen()
    {
        if (!bar) return;
        if (suspended() || closing) {
            events.stop();
            KillTimer(input, refreshWindows);
            refreshPending = 0;
        } else if (!events.active()) {
            events.start(input, 0, [this](HWND window) {
                if (bar) bar->windowDestroyed(window);
            });
        }
        bar->eventsActive(events.active());
        bar->windowsChanged();
    }

    void tickFade()
    {
        if (!bar || blocked()) return;
        fade.sample(lume::platform::windows::AnimationSeconds(), bar->reducedMotion());
        bar->visibilityFrames(fade.active());
        if (fade.hiding() && !fade.active()) {
            tucked = true;
            pause(L"自动隐藏 · 采集已停止", VG_REVOKED, S_OK, Stop::Retract);
            return;
        }
        const auto alpha = fade.alpha();
        if (!SetLayeredWindowAttributes(live ? visual : input, 0, alpha, LWA_ALPHA) ||
            !bar->setOpacity(alpha))
            pause(L"窗口合成不可用", VG_DEVICE, E_FAIL);
    }

    bool revealDock()
    {
        if (!bar || !tucked || revealing || restricted() || prompting || host.closing()) return false;
        // Shell and virtual desktop calls can pump lock, display or F4
        // messages. Never let an older reveal undo the resulting stop.
        const auto generation = epoch;
        revealing = true;
        struct Reset { bool& flag; ~Reset() { flag = false; } } reset{revealing};
        const auto eligible = [&] {
            return generation == epoch && tucked && !restricted() && !prompting && !host.closing() &&
                   (demo || !displays.stopPending());
        };
        if (dock::primaryFullscreen(input, monitor, true) || !eligible()) return false;
        // Never reuse a hidden frame, including during rapid edge oscillation.
        bar->sync(true);
        if (!eligible() || !layout() || !eligible()) return false;
        ++epoch;
        tucked = false;
        discardActivation();
        KillTimer(input, edgeProbe);
        fade.start(true, lume::platform::windows::AnimationSeconds(), demo || bar->reducedMotion(), true);
        tickFade();
        keepVisibleUntil = GetTickCount64() + 1500;
        host.activity(VG_DOCK_NEAR);
        ShowWindow(input, SW_SHOWNOACTIVATE);
        if (blocked() || host.closing() || !IsWindowVisible(input)) return false;
        bar->status(false, false, demo ? L"演示模式 · 按 F4 退出" :
                    pendingResume ? L"正在恢复玻璃" : L"纯色 · 从 V 菜单重新开启玻璃");
        bar->show();
        publish();
        resumeIfReady();
        return IsWindowVisible(input) != FALSE;
    }

    void updateVisibility()
    {
        if (!bar) return;
        auto& state = host.dock->visibility;
        if (restricted() || prompting || (!tucked && (!IsWindowVisible(input) || IsIconic(input)))) {
            host.activity(VG_DOCK_BLOCKED);
            if (!blocked() && fade.active()) {
                fade = {};
                tickFade();
            }
            return;
        }
        const auto mode = state.mode();
        if (mode == VG_DOCK_FLOAT) {
            if (tucked) revealDock();
            else {
                host.activity(0);
                if (fade.active()) {
                    if (fade.hiding()) fade.start(true, lume::platform::windows::AnimationSeconds(), bar->reducedMotion());
                    tickFade();
                }
            }
            return;
        }
        const auto foreground = GetForegroundWindow();
        const bool maximized = mode == VG_DOCK_AVOID && (scriptedMaximized(input) ||
            (foreground && foreground != input &&
            IsWindowVisible(foreground) && !IsIconic(foreground) && IsZoomed(foreground) &&
            MonitorFromWindow(foreground, MONITOR_DEFAULTTONULL) == monitor));
        const auto& g = view.geometry;
        RECT zone = g.panel;
        const LONG halo = std::lround(12 * g.scale);
        InflateRect(&zone, halo, halo);
        const auto side = dock::layout::popupEdge(g.dockEdge);
        const auto strip = std::max(1L, std::lround(20 * g.scale));
        switch (side) {
        case lume_dock::Edge::Left:
            zone.left = g.area.left;
            if (tucked) zone.right = zone.left + strip;
            break;
        case lume_dock::Edge::Right:
            zone.right = g.area.right;
            if (tucked) zone.left = zone.right - strip;
            break;
        case lume_dock::Edge::Top:
            zone.top = g.area.top;
            if (tucked) zone.bottom = zone.top + strip;
            break;
        default:
            zone.bottom = g.area.bottom;
            if (tucked) zone.top = zone.bottom - strip;
        }
        POINT p{};
        const bool known = dockPointer(input, p);
        // An inaccessible pointer (e.g. a desktop switch) is not an edge hit.
        if (tucked && !known && !demo) return;
        const auto local = relative(p);
        const lume_dock::Screen display{{0, 0, width(screen), height(screen)}, g.area};
        // Lume's work-area edge also reveals a left/right-aligned Dock
        // outside its footprint. Never consume the taskbar's own pixels.
        const bool edge = tucked && known &&
            lume_dock::DockSummonEdge::AtEdge(local, display, side);
        const bool nearby = demo || choosingBinding || displays.isolated() || (!live && session && !session->cancelled()) ||
            !known || edge || PtInRect(&zone, local) ||
            GetTickCount64() < keepVisibleUntil || bar->interacting() || editor.visible() || finishing ||
            (!tucked && desktop && desktop->interacting());
        const bool retract = host.activity((nearby ? VG_DOCK_NEAR : 0) |
                                            (maximized ? VG_DOCK_MAXIMIZED : 0));
        if (tucked) {
            if (nearby || (mode == VG_DOCK_AVOID && !maximized)) revealDock();
        } else {
            const bool hide = retract && !nearby;
            const bool turn = hide != fade.hiding();
            if (turn) fade.start(!hide, lume::platform::windows::AnimationSeconds(), bar->reducedMotion());
            if (turn || fade.active()) tickFade();
        }
    }

    // A monitor handle can survive a change of output or profile ownership.
    // Compare the local route, not the scan counter (ordinary rescans must
    // preserve a same-screen reveal grant).
    void refreshDisplays(bool spawn)
    {
        const auto previous = displays.identityEpoch();
        displays.refresh(spawn);
        profileCheckAt = GetTickCount64() + 1000;
        if (previous == displays.identityEpoch() && monitor == displays.screen()) return;
        bar->isolateProfile(displays.isolated());
        pause(displays.isolated() ? L"屏幕配置已隔离 · 主 Dock 按 F7 核对" :
                                   L"显示器已变化 · 按 F5 重新授权", VG_REVOKED, S_OK, Stop::Revoke);
        if (displays.connected() && !closing) layout();
    }

    bool verifyDisplayScope()
    {
        if (!bar) return true;
        if (displays.isolated()) return false;
        // A different coordinator can change the map without WM_DISPLAYCHANGE.
        // Only reread the small map here. Run a full topology scan on failure.
        profileCheckAt = GetTickCount64() + 1000;
        uint64_t key{};
        if (vg_profile_scope(&key) >= 0) return true;
        refreshDisplays(false);
        rescanAt = GetTickCount64() + 750;
        return false;
    }

    void rebindDisplay()
    {
        if (!bar || choosingBinding || blocked() || prompting || editor.visible() || demo) return;
        if (displays.satellite()) { bar->notice(L"请在主 Dock 按 F7 核对屏幕"); return; }
        choosingBinding = true;
        struct Reset { bool& flag; ~Reset() { flag = false; } } reset{choosingBinding};
        bar->cancelActions();
        refreshDisplays(false);
        rescanAt = GetTickCount64() + 750;
        if (!displays.connected() || blocked() || demo) return;
        for (size_t option = 0; ; ++option) {
            const auto request = displays.rebinding(option);
            if (!request) {
                // An isolated startup used defaults. Never publish those
                // defaults into a recovered profile during the same process.
                bar->notice(!displays.isolated() ? L"当前没有需要重新绑定的屏幕" :
                    displays.topology().resolve(0, 0) ? L"配置已隔离 · 请重启 Dock 重新载入" :
                    L"请恢复扩展显示并重启 Dock 重新核对");
                return;
            }
            const bool more = option + 1 < request->count;
            const auto message = request->prompt + (more ?
                L"\n\n选择“是”确认本项，“否”查看下一项，“取消”保留现状。" : L"");
            const auto previous = epoch;
            const auto result = MessageBoxW(input, message.c_str(), L"琉境 · 重新绑定屏幕配置",
                MB_TOPMOST | MB_ICONWARNING | (more ? MB_YESNOCANCEL | MB_DEFBUTTON3 : MB_YESNO | MB_DEFBUTTON2));
            if (closing || blocked() || demo || previous != epoch || displays.stopPending()) return;
            if (more && result == IDNO) continue;
            if (result != IDYES) return;
            // Revoke before publishing a new route, even if its final CAS fails.
            pause(L"正在核对屏幕 · 已停止采集", VG_REVOKED, S_OK, Stop::Revoke);
            if (!closing && !blocked() && !demo) {
                const bool saved = displays.commitBinding(*request);
                bar->isolateProfile(displays.isolated());
                if (displays.connected()) layout();
                bar->notice(saved ? L"已保存绑定 · 请重启 Dock 后重新授权" :
                            L"屏幕或配置已变化 · 未保存，请按 F7 重试");
            }
            return;
        }
    }

    void refresh()
    {
        if (bar && !closing) {
            const auto now = GetTickCount64();
            if (!choosingBinding && rescanAt && now >= rescanAt) {
                rescanAt = 0;
                refreshDisplays(!suspended());
                if (displays.enabled() || displays.satellite() || displays.isolated())
                    rescanAt = GetTickCount64() + 5000;
            } else if (!displays.isolated() && !choosingBinding && now >= profileCheckAt) {
                verifyDisplayScope();
            }
            if (!displays.connected()) {
                SendMessageW(input, WM_CLOSE, 0, 0);
                return;
            }
        }
        // Hooks only invalidate tokens. Refresh and capture stay outside the callback.
        // Recheck actual foreground state on the UI thread even on a missed event.
        if (refreshPending) {
            KillTimer(input, refreshWindows);
            if (events.consume(std::exchange(refreshPending, 0)) && bar) bar->windowsChanged();
        }
        if (!closing && !prompting && !suspended())
            restrict(full, scriptedFullscreen(input) || dock::primaryFullscreen(input, monitor));
        reconcile();
        retirementStatus();
        syncPresentation();
        updateVisibility();
        if (bar && !blocked() && !prompting && IsWindowVisible(input) && !IsIconic(input) &&
            bar->sync(true)) layout();
    }

    bool activationReady{};
    void checkActivation()
    {
        const auto wake = e15::consumeActivation();
        if (wake == e15::Wake::Absent) return;
        if (!activationReady) {
            activationReady = true;
            observeActivation(input, ActivationResult::Ready);
        }
        if (wake == e15::Wake::Idle) return;
        observeActivation(input, ActivationResult::Received);
        const auto issuedEpoch = epoch;
        const auto allowed = [&] {
            return epoch == issuedEpoch && !blocked() && !prompting && !demo && !choosingBinding && !finishing &&
                   !fade.active() && !displays.stopPending() && !displays.isolated() &&
                   IsWindowEnabled(input) && !host.closing();
        };
        const auto route = [&] {
            if (wake != e15::Wake::Fresh) return ActivationResult::Expired;
            if (!allowed()) return ActivationResult::Protected;
            if (dock::primaryFullscreen(input, monitor, true)) return ActivationResult::Fullscreen;
            if (!allowed()) return ActivationResult::Protected;
            return bar->focusFromLaunch() ? ActivationResult::Focus : ActivationResult::Busy;
        };
        observeActivation(input, route());
    }

    void projectDesktop()
    {
        if (desktop && !closing) {
            if (desktop->takeStop()) pause(L"纯色 · 已停止采集");
            desktop->tick(epoch, view.geometry.dockEdge, captureState(), suspended() || hidden,
                          full, demo, satellitesReady, groupStatus);
        }
    }

    void check()
    {
        nextCheck = GetTickCount64() + statePeriod;
        dispatch();
        if (!closing || session) refresh();
        // Stop requests and profile changes are processed before focus.
        if (bar && !closing) checkActivation();
        projectDesktop();
        if (GetTickCount64() >= nextCheck) nextCheck = GetTickCount64() + statePeriod;
    }

    LRESULT handle(UINT msg, WPARAM w, LPARAM l)
    {
        if (desktop && !closing) {
            if (msg == e15::DesktopRuntime::wake) { projectDesktop(); return 0; }
            if (msg == dock::Bar::restoreWindows) { desktop->restore(); return 0; }
            if (msg == dock::Bar::openDesktop || (msg == WM_KEYDOWN && w == VK_F8)) {
                if (!restricted() && !editor.visible() && !prompting && IsWindowEnabled(input) &&
                    !(l & (1LL << 30))) {
                    bar->cancelActions();
                    projectDesktop();
                    desktop->open(msg == WM_KEYDOWN && GetKeyState(VK_SHIFT) < 0);
                }
                return 0;
            }
            if (msg == WM_TIMECHANGE || msg == WM_SETTINGCHANGE || msg == WM_SYSCOLORCHANGE ||
                msg == WM_DPICHANGED || msg == WM_DISPLAYCHANGE) desktop->refresh();
        }
        if (msg == dock::Bar::visibilityFrame) {
            if (fade.active() && !blocked()) {
                if (fade.hiding()) updateVisibility();
                else tickFade();
            }
            return 0;
        }
        if (msg == dock::Displays::stopForPresentation && bar && !closing) {
            syncPresentation();
            return 0;
        }
        // Disabled owners can still receive posted keys. Keep explicit
        // stop/presentation available while the user reviews a dialog.
        if (bar && msg == WM_KEYDOWN && w != '3' && w != VK_F4 && !IsWindowEnabled(input)) return 0;
        if (msg == WM_KEYDOWN && w == VK_F7 && bar) {
            if (!(l & (1LL << 30))) rebindDisplay();
            return 0;
        }
        if (msg == dock::Bar::configureDisplays && bar && !closing && !dock::displayKey() &&
            !demo && !blocked() && !prompting && !editor.visible()) {
            if (displays.isolated()) { rebindDisplay(); return 0; }
            const bool enable = !displays.enabled();
            const auto previous = displays.identityEpoch();
            if (MessageBoxW(input, enable ?
                L"为每块显示器开启独立 Dock？每屏独立保存布局和固定项。其他屏幕以纯色启动，需分别授权玻璃。"
                L"此设置会保留。按 F4 可让所有屏幕进入演示模式。" :
                L"关闭其他显示器的 Dock 并回到主屏？各屏设置将保留。",
                L"多屏独立 Dock", MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION) == IDYES &&
                !demo && !blocked() && !closing) {
                if (previous != displays.identityEpoch() || displays.isolated() || !displays.configure())
                    bar->notice(L"未保存 · 请检查配置或其他实例的修改");
                else {
                    if (displays.screen() != monitor || previous != displays.identityEpoch()) {
                        bar->isolateProfile(displays.isolated());
                        pause(L"已切换显示器 · 请重新授权");
                        layout();
                    }
                    bar->notice(enable ? L"多屏独立 Dock 已开启" : L"仅在主屏显示");
                }
            }
            return 0;
        }
        if (msg == WM_KEYDOWN && w == '3' && !closing) {
            pause(L"纯色 · 已停止采集");
            return 0;
        }
        if (msg == WM_KEYDOWN && (w == VK_F4 || w == VK_F5)) {
            if (closing || (l & (1LL << 30))) return 0;
            if (w == VK_F4) {
                if (bar && displays.satellite()) {
                    displays.requestPresentation();
                    syncPresentation();
                    bar->notice(L"请在主 Dock 按 F4 退出演示模式");
                    return 0;
                }
                presentation(!demo);
                syncPresentation();
                if (bar && !demo) rescanAt = GetTickCount64() + 500;
            }
            else if (!live && !session && !demo) request(view.material);
            else if (bar && demo) bar->notice(L"请先按 F4 退出演示模式");
            return 0;
        }
        if (msg == dock::Launcher::settingsRequested) {
            // The message carries no command. Consume one in-process choice
            // synchronously, after the search window has relinquished focus.
            if (!bar || w || l) return 0;
            const auto page = bar->takeSettings();
            if (!page || closing || demo || choosingBinding || displays.isolated() ||
                editor.visible() || !verifyDisplayScope() || !canEdit()) return 0;
            if (*page == dock::launcher::SettingsPage::Material && !live) {
                bar->notice(L"材质设置需要实时玻璃 · 请按 F5 确认授权");
                return 0;
            }
            bar->cancelActions();
            editKey(VK_F2, *page == dock::launcher::SettingsPage::Dock);
            return 0;
        }
        if (msg == MaterialEditor::changed) {
            if (editor.visible() && w >= VG_EDIT_PREVIEW && w <= VG_EDIT_CANCEL) edit(uint32_t(w));
            return 0;
        }
        if (msg == dock::Bar::changeVisibility && bar) {
            if (!editor.visible() && w <= VG_DOCK_AVOID && host.defaults(view.params.preset))
                edit(VG_EDIT_VISIBILITY, uint32_t(w));
            return 0;
        }
        if (msg == WM_KEYDOWN && (w == VK_F2 || w == VK_F3)) {
            if (bar && displays.isolated()) { bar->notice(L"配置已隔离 · 按 F7 核对屏幕"); return 0; }
            if (!(l & (1LL << 30))) {
                if (bar) bar->cancelActions();
                editKey(w);
            }
            return 0;
        }
        if (bar) {
            if (auto result = bar->handle(msg, w, l, !restricted() && !prompting)) return *result;
            if ((blocked() || prompting) && ((msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) ||
                msg == WM_KEYDOWN)) return 0;
        }
        switch (msg) {
        case WM_PAINT: paint(); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_SHOWWINDOW:
            if (!w && !blocked() && (session || prompting)) pause(L"采集已暂停");
            if (bar) {
                if (!w) bar->hide(tucked && !restricted());
                else if (!revealing) PostMessageW(input, dock::Bar::relayout, 0, 0);
            }
            break;
        case WM_SIZE:
            if (w == SIZE_MINIMIZED && !closing) pause(L"采集已暂停");
            if (bar && w == SIZE_RESTORED && !blocked() && IsWindowVisible(input)) bar->show();
            break;
        case WM_SETCURSOR:
            if (LOWORD(l) == HTCLIENT) {
                POINT p{};
                GetCursorPos(&p);
                SetCursor(LoadCursorW(nullptr, cursorFor(hit(relative(p)))));
                return TRUE;
            }
            break;
        case WM_LBUTTONDOWN: {
            down = pointer(l);
            startRect = view.geometry.panel;
            drag = hit(down);
            if (drag != HTTRANSPARENT) {
                SetFocus(input);
                SetCapture(input);
            }
            return 0;
        }
        case WM_MOUSEMOVE:
            if ((w & MK_LBUTTON) && GetCapture() == input && drag != HTTRANSPARENT &&
                drag != HTCLOSE && drag != HTMINBUTTON) {
                const POINT p = pointer(l);
                view.geometry.drag(startRect, drag, p.x - down.x, p.y - down.y);
                place();
            }
            return 0;
        case WM_LBUTTONUP: {
            const int action = drag;
            stopDrag();
            if (action == hit(pointer(l))) {
                if (action == HTCLOSE) PostMessageW(input, WM_CLOSE, 0, 0);
                if (action == HTMINBUTTON) pause(L"纯色 · 已停止采集");
            }
            return 0;
        }
        case WM_CANCELMODE: stopDrag(); return 0;
        case WM_CAPTURECHANGED: drag = HTTRANSPARENT; return 0;
        case WM_MOUSEWHEEL: {
            const auto p = relative(mouse(l));
            if (drag == HTTRANSPARENT && view.geometry.hit(p) != HTTRANSPARENT) {
                view.geometry.zoom(p, std::pow(1.1f, GET_WHEEL_DELTA_WPARAM(w) / float(WHEEL_DELTA)));
                place();
            }
            return 0;
        }
        case WM_LBUTTONDBLCLK:
            if (hit(pointer(l)) == HTCAPTION)
                request(live && view.material == Material::Clear ? Material::Frost : Material::Clear);
            return 0;
        case WM_RBUTTONUP: pause(L"纯色 · 已停止采集"); return 0;
        case WM_KEYDOWN:
            if (!(l & (1LL << 30)) || (w >= VK_LEFT && w <= VK_DOWN)) key(w);
            return 0;
        case dock::Bar::reveal: return revealDock();
        case dock::Bar::relayout:
            if (bar && !blocked() && !prompting) layout();
            return 0;
        case VgHost::dispatch:
            dispatch();
            if (bar && !blocked() && !prompting && bar->sync(false)) layout();
            return 0;
        case DesktopSession::changed:
            if (w == epoch || (session && session->done())) reconcile();
            else if (displaySource || desktop) observeStaleFrame(input, w);
            return 0;
        case dock::WindowEvents::changed:
            if (bar && !refreshPending && events.waiting(w)) {
                // Hold the ticket until the actual refresh, so a stream of
                // events cannot flood the queue or push the timer back.
                refreshPending = w;
                SetTimer(input, refreshWindows, 60, nullptr); // State timer is the fallback.
            }
            return 0;
        case WM_TIMER:
            if (w == edgeProbe && tucked && !restricted()) updateVisibility();
            if (w == refreshWindows && refreshPending && !closing) refresh();
            if (w == checkState && (!bar || GetTickCount64() >= nextCheck)) check();
            return 0;
        case WM_WTSSESSION_CHANGE:
            if (w == WTS_SESSION_LOCK || w == WTS_SESSION_UNLOCK)
                restrict(locked, w == WTS_SESSION_LOCK);
            else if (w == WTS_CONSOLE_DISCONNECT || w == WTS_REMOTE_DISCONNECT)
                restrict(disconnected, true);
            else if (w == WTS_CONSOLE_CONNECT || w == WTS_REMOTE_CONNECT)
                restrict(disconnected, false);
            else return 0;
            listen();
            return 0;
        case WM_POWERBROADCAST:
            if (w == PBT_APMSUSPEND) restrict(asleep, true);
            if (w == PBT_APMRESUMEAUTOMATIC || w == PBT_APMRESUMESUSPEND) restrict(asleep, false);
            listen();
            return TRUE;
        case WM_ENABLE:
            // Consume any request queued while a modal owner was disabled.
            if (w) discardActivation();
            break;
        case WM_DEVICECHANGE:
            if (bar && !closing && monitor && w == DBT_DEVNODES_CHANGED)
                rescanAt = GetTickCount64() + 250;
            break;
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            if (monitor && !closing && updateTheme(true) && !blocked()) {
                if (bar && IsWindowVisible(input)) bar->show();
                if (bar && live && session && !session->cancelled()) session->submit(renderView());
            }
            if (w != SPI_SETWORKAREA) break;
            // A taskbar change may broadcast synchronously during temporary
            // reveal. Only reflow the same verified monitor. Never grant or
            // renew capture here, and keep the requesting menu alive.
            if (desktop && monitor && !closing && !suspended() && displays.screen() == monitor &&
                !displays.isolated() && verifyDisplayScope()) {
                MONITORINFO info{sizeof(info)};
                if (GetMonitorInfoW(monitor, &info) && EqualRect(&screen, &info.rcMonitor)) {
                    if (!layout()) pause(L"工作区更新失败", VG_DEVICE, E_FAIL);
                    return 0;
                }
            }
            [[fallthrough]];
        case WM_DPICHANGED:
        case WM_DISPLAYCHANGE:
            if (monitor && !closing) {
                pause(L"显示设置已变更");
                if (bar && msg == WM_DISPLAYCHANGE) {
                    displays.refresh(false);
                    bar->isolateProfile(displays.isolated());
                    rescanAt = GetTickCount64() + 750;
                    if (!displays.connected()) {
                        PostMessageW(input, WM_CLOSE, 0, 0);
                        return 0;
                    }
                }
                layout();
            }
            return 0;
        case WM_CLOSE:
            if (closing) return 0;
            closing = true;
            listen();
            pause(L"正在退出");
            if (desktop) desktop->stop();
            if (!session) DestroyWindow(input);
            return 0;
        case WM_DESTROY:
            if (desktop) desktop->stop();
            events.stop();
            KillTimer(input, refreshWindows);
            host.attach(nullptr);
            KillTimer(input, checkState);
            if (registered) WTSUnRegisterSessionNotification(input);
            if (visual) DestroyWindow(visual);
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(input, msg, w, l);
    }
};

LRESULT CALLBACK inputProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
{
    auto* panel = reinterpret_cast<Panel*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        panel = static_cast<Panel*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        panel->input = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(panel));
    }
    return panel ? panel->handle(msg, w, l) : DefWindowProcW(hwnd, msg, w, l);
}

int run(HINSTANCE instance, VgHost& host)
{
    theme::select(host.dock ? 0u : 2u);
    WNDCLASSW wc{};
    wc.hInstance = instance;
    wc.lpfnWndProc = visualProc;
    const auto surface = host.dock ? L"VitraDockSurface" : visualClass;
    wc.lpszClassName = surface;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return 1;
    wc.lpfnWndProc = inputProc;
    wc.lpszClassName = host.dock ? L"VitraDockPanel" : panelClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(101));
    wc.style = CS_DBLCLKS;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return 1;

    Panel panel{host};
    // Initialization can fail after creating one or both windows. Destroy them
    // on the STA while the panel and its notification registrations still exist.
    struct Cleanup {
        Panel& panel;
        ~Cleanup() {
            if (panel.input && IsWindow(panel.input)) DestroyWindow(panel.input);
        }
    } cleanup{panel};
    constexpr DWORD top = WS_EX_TOPMOST | WS_EX_LAYERED;
    panel.input = CreateWindowExW(top | (host.dock ? WS_EX_TOOLWINDOW : WS_EX_APPWINDOW),
        wc.lpszClassName, host.dock ? L"Vitra Dock" : title, WS_POPUP,
        0, 0, 1, 1, nullptr, nullptr, instance, &panel);
    if (!panel.input || !SetLayeredWindowAttributes(panel.input, 0, 255, LWA_ALPHA)) return 1;
    panel.visual = CreateWindowExW(top | WS_EX_NOREDIRECTIONBITMAP | WS_EX_TRANSPARENT |
        WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, surface, L"", WS_POPUP,
        0, 0, 1, 1, nullptr, nullptr, instance, nullptr);
    if (panel.visual && !SetLayeredWindowAttributes(panel.visual, 0, 255, LWA_ALPHA)) {
        DestroyWindow(panel.visual);
        panel.visual = nullptr;
    }
    panel.registered = WTSRegisterSessionNotification(panel.input, NOTIFY_FOR_THIS_SESSION) != FALSE;
    if (host.dock) {
        if (!panel.displays.start(panel.input)) return 1;
        if (panel.displaySource) {
            scriptedDisplayPanel(panel.input);
            if (!panel.displays.satellite() && !panel.displays.enabled() && !panel.displays.configure())
                return 1;
        }
        MONITORINFO info{sizeof(info)};
        if (!GetMonitorInfoW(panel.displays.screen(), &info)) return 1;
        SetWindowPos(panel.input, nullptr, info.rcMonitor.left, info.rcMonitor.top, 1, 1,
                     SWP_NOACTIVATE | SWP_NOZORDER);
        panel.bar = std::make_unique<dock::Bar>(host, panel.input, panel.editor, panel.displays, scriptedTray());
        panel.bar->isolateProfile(panel.displays.isolated());
        if (!panel.bar->create()) return 1;
        panel.listen();
        panel.rescanAt = GetTickCount64() + 750;
    }
    if (!panel.layout() || !SetTimer(panel.input, checkState, statePeriod, nullptr)) return 1;
    if (!panel.registered || !panel.visual) panel.status = L"窗口保护不可用";
    if (panel.bar && dock::primaryFullscreen(panel.input, panel.monitor)) {
        panel.full = panel.manual = true;
    } else {
        ShowWindow(panel.input, panel.bar ? SW_SHOWNOACTIVATE : SW_SHOWNORMAL);
        if (panel.bar && !panel.bar->show()) return 1;
    }
    UpdateWindow(panel.input);
    host.attach(panel.input);
    panel.publish();
    // Existing windows may predate hook registration. Seed the controller
    // before the first periodic fallback, including a solid-only startup.
    if (panel.bar) panel.check();
    else panel.dispatch();
    if (panel.bar && !panel.closing && desktopRuntime()) {
        auto runtime = std::make_unique<e15::DesktopRuntime>(
            panel.input, *panel.bar, panel.displays, desktopRuntime() == 2);
        if (runtime->create()) {
            panel.desktop = std::move(runtime);
            panel.projectDesktop();
        } else panel.bar->notice(L"桌面入口初始化失败，请用 --restore-taskbar 确认恢复");
    }
    if (panel.bar) panel.displays.ready();
    if (panel.bar && panel.displays.isolated())
        panel.bar->notice(L"屏幕身份待核对 · 本次纯色启动，主 Dock 按 F7");
    MSG msg{};
    int result{};
    for (;;) {
        if (panel.bar && !panel.closing) {
            // WM_TIMER is low priority. Keep the same deadline even during
            // sustained posted messages. The HWND timer covers modal pumps.
            static UINT_PTR spins{}, timeouts{}, checks{}, empty{}, messages[65536]{}, most{}, peak{}, zero{};
            if ((++spins%4096)==0) {
                SetPropW(panel.input,L"spins",HANDLE(spins));SetPropW(panel.input,L"empty",HANDLE(empty));
                SetPropW(panel.input,L"checks",HANDLE(checks));SetPropW(panel.input,L"timeouts",HANDLE(timeouts));
                SetPropW(panel.input,L"zero",HANDLE(zero));SetPropW(panel.input,L"most",HANDLE(most));SetPropW(panel.input,L"peak",HANDLE(peak));
            }
            const auto now = GetTickCount64();
            if (now >= panel.nextCheck) {
                ++checks; panel.check();
                continue;
            }
            const auto timeout = panel.bar->motionWait(DWORD(panel.nextCheck - now),
                                                       !panel.restricted() && !panel.prompting);
            const auto wait = MsgWaitForMultipleObjectsEx(0, nullptr, timeout,
                                                           QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            if (wait == WAIT_FAILED) return 1;
            if (!timeout) ++zero;
            if (wait == WAIT_TIMEOUT) {++timeouts; continue;}
            if (!PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {++empty;continue;}
            if (msg.message==WM_PAINT && !(spins%256)) {
                SetPropW(panel.input,L"paintHwnd",msg.hwnd);
                SetPropW(panel.input,L"update",HANDLE(UINT_PTR(GetUpdateRect(msg.hwnd,nullptr,FALSE))));
                SetPropW(panel.input,L"paintRole",HANDLE(UINT_PTR(msg.hwnd==panel.input?1:msg.hwnd==panel.visual?2:3)));
            }
            if (msg.message<65536 && ++messages[msg.message]>peak) {most=msg.message;peak=messages[most];}
            if (msg.message == WM_QUIT) break;
        } else if ((result = GetMessageW(&msg, nullptr, 0, 0)) <= 0) break;
        if (panel.desktop && panel.desktop->translate(msg)) continue;
        if (panel.editor.route(msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return result == -1 ? 1 : int(msg.wParam);
}

} // namespace
int runDesktop(VgHost& host)
{
    DesktopApartment apartment;
    if (FAILED(apartment.start())) return 1;
    BufferedPaintInit();
    const int result = run(GetModuleHandleW(nullptr), host);
    BufferedPaintUnInit();
    return FAILED(apartment.close()) ? 1 : result;
}
} // namespace vitra
