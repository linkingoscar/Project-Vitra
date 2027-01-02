#include <cstdio>
#include "widgets.h"
#include "e15/g/layers.h"
#include "e15/g/time_view.h"
#include "e15/g/timing.h"
#include "e15/r/editor.h"

#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

namespace vitra::e15 {
namespace {
using Id = std::uint64_t;
constexpr PCWSTR widgetClass = L"VitraTimeSurface";

bool local(HWND hwnd)
{
    return hwnd && GetWindowThreadProcessId(hwnd, nullptr) == GetCurrentThreadId();
}

bool protectedWindow(HWND hwnd)
{
    DWORD mode{};
    return local(hwnd) && GetWindowDisplayAffinity(hwnd, &mode) && mode == WDA_EXCLUDEFROMCAPTURE;
}

// One resizable BGRA drawing surface for the UI thread, not a full bitmap
// cache per instance. UpdateLayeredWindow copies the finished pixels.
struct Canvas {
    HDC dc{};
    HBITMAP bitmap{};
    HGDIOBJ original{};
    SIZE size{};
    void* data{};

    void clear()
    {
        if (original) SelectObject(dc, original);
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        dc = nullptr;
        bitmap = nullptr;
        original = nullptr;
        data = nullptr;
        size = {};
    }
    ~Canvas() { clear(); }

    bool fit(SIZE next)
    {
        if (size.cx == next.cx && size.cy == next.cy) return data != nullptr;
        clear();
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = next.cx;
        info.bmiHeader.biHeight = -next.cy;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        dc = CreateCompatibleDC(nullptr);
        if (!dc) return false;
        bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &data, nullptr, 0);
        if (!bitmap || !data) return false;
        original = SelectObject(dc, bitmap);
        if (!original) return false;
        size = next;
        return true;
    }

    // Some compositors cannot report affinity until the layered window has
    // a backing surface. Only prime a hidden window with a transparent pixel.
    bool prime(HWND hwnd)
    {
        if (IsWindowVisible(hwnd) || !fit({1, 1})) return false;
        *static_cast<std::uint32_t*>(data) = 0;
        POINT zero{};
        BLENDFUNCTION alpha{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        const auto ok = UpdateLayeredWindow(hwnd, nullptr, nullptr, &size, dc, &zero, 0, &alpha, ULW_ALPHA);
        return ok && protectedWindow(hwnd);
    }

    bool submit(HWND hwnd, const g::Face& face, g::TimeView& view, const theme::Colors& colors)
    {
        const auto p = face.geometry.panel;
        if (!fit({p.right - p.left, p.bottom - p.top})) return false;
        std::span pixels{static_cast<std::uint32_t*>(data), size_t(size.cx) * size.cy};
        if (!view.paint(pixels, face, GetFocus() == hwnd, colors)) return false;
        POINT at{p.left, p.top}, zero{};
        BLENDFUNCTION alpha{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        return UpdateLayeredWindow(hwnd, nullptr, &at, &size, dc, &zero, 0, &alpha, ULW_ALPHA) != FALSE;
    }
};
} // namespace

struct Widgets::Impl final : g::TimeHost {
    struct Pane {
        Impl& host;
        Id id{};
        g::Role role;
        g::TimeView view;
        g::LayerTrace trace;
        HWND hwnd{};
        g::Face face{};
        Style style{};
        g::Hit pressed{};
        bool visible{};
        std::uint64_t sequence{};

        Pane(Impl& parent, Id key, g::Role kind) : host(parent), id(key), role(kind),
            view(parent.feed, kind), trace(kind == g::Role::Clock ? Layer::Clock : Layer::Calendar) {}
        ~Pane()
        {
            hide();
            if (hwnd) DestroyWindow(hwnd);
        }
        void hide()
        {
            if (!visible) return;
            visible = false;
            pressed = {};
            if (GetCapture() == hwnd) ReleaseCapture();
            view.show(false);
            trace.cancel();
            if (hwnd) ShowWindow(hwnd, SW_HIDE);
        }
        bool create();
        bool draw(Reason reason = Reason::Idle);
        bool place(RECT pixels, Style requested);
        void act(g::Response response);
        static LRESULT CALLBACK procedure(HWND hwnd, UINT msg, WPARAM w, LPARAM l);
    };

    HWND owner{};
    WidgetRoutes routes;
    Context context{};
    r::Area area{};
    bool paused{true}, requireExclusion{};
    HWND returnTo{};
    UINT_PTR timer{};
    Canvas canvas;
    g::TimeFeed feed{*this};
    g::TimeView top{feed, g::Role::TopBar};
    Pane calendar{*this, 0, g::Role::Popup};
    std::map<Id, std::unique_ptr<Pane>> panes;

    ~Impl() { suspend(); }

    void replaceWake(g::Wake wake) override
    {
        if (timer && calendar.hwnd) KillTimer(calendar.hwnd, timer);
        timer = wake.token && calendar.hwnd
            ? SetTimer(calendar.hwnd, wake.token, wake.delayMs, nullptr) : 0;
    }

    // The hidden popup owns the sole timer, including when only the
    // top bar is visible. A late token cannot rearm a suspended feed.
    void changed()
    {
        if (paused) return;
        if (calendar.visible) calendar.draw();
        for (auto& [id, pane] : panes)
            if (pane->visible) pane->draw();
        if (top.takeChange() && routes.timeChanged) routes.timeChanged();
    }

    void dismiss(bool restore)
    {
        HWND target = std::exchange(returnTo, nullptr);
        calendar.hide();
        if (restore && local(target) && IsWindowVisible(target) && IsWindowEnabled(target)) SetFocus(target);
    }

    // Retracting the Dock retires capture, not the same screen's local
    // clock controls. No old gesture, popup, frame or wake can cross epochs.
    void retire()
    {
        dismiss(false);
        for (auto& [id, pane] : panes) {
            pane->pressed = {};
            if (pane->hwnd && GetCapture() == pane->hwnd) ReleaseCapture();
            pane->trace.cancel();
        }
        feed.refresh();
    }

    void suspend()
    {
        paused = true;
        dismiss(false);
        top.show(false);
        panes.clear();
        canvas.clear();
    }
};

bool Widgets::Impl::Pane::create()
{
    const bool popup = role == g::Role::Popup;
    // An owned popup follows the topmost Dock. Pinned desktop windows
    // deliberately have no topmost owner and never take focus on startup.
    hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_LAYERED | (popup ? WS_EX_TOPMOST : 0),
        widgetClass, role == g::Role::Clock ? L"琉境时钟" : L"琉境月历", WS_POPUP,
        0, 0, 1, 1, popup ? host.owner : nullptr, nullptr, GetModuleHandleW(nullptr), this);
    if (!hwnd) return false;
    SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE);
    return true;
}

bool Widgets::Impl::Pane::draw(Reason reason)
{
    if (!visible || !hwnd || host.paused) return false;
    if (host.requireExclusion && !protectedWindow(hwnd)) {
        hide();
        return false;
    }
    if (view.takeChange()) ++sequence;
    // The Dock's cached strip is not proof of coverage of this window.
    // No secondary capture, screenshot cache or unverified glass underlay.
    const auto look = g::resolve(host.context, style, {}, {});
    const auto plan = trace.begin({host.context, face.geometry, look, sequence}, {}, reason);
    if (!plan.draw()) {
        trace.finish(plan.frame, host.context, g::nowUs(), g::Outcome::Skipped);
        return true;
    }
    const auto submitted = host.canvas.submit(hwnd, face, view, look.colors);
    SetPropW(host.owner,L"didSubmit",HANDLE(UINT_PTR(submitted)));SetPropW(host.owner,L"after",HANDLE(UINT_PTR(protectedWindow(hwnd))));
    const bool ok = submitted &&
                    (!host.requireExclusion || protectedWindow(hwnd));
    const auto sample = trace.finish(plan.frame, host.context, g::nowUs(),
                                     ok ? g::Outcome::Submitted : g::Outcome::Failed);
    if (sample && host.routes.sample) host.routes.sample(id, *sample);
    if (!ok) {
        hide();
        return false;
    }
    const auto label = (role == g::Role::Clock ? L"时钟 " + view.digits() : L"月历 " + view.name({g::Part::Day, view.selection()}))
        + L" · " + view.name(view.focus());
    SetWindowTextW(hwnd, label.c_str());
    return true;
}

bool Widgets::Impl::Pane::place(RECT pixels, Style requested)
{
    auto& geo = face.geometry;
    if (visible && !EqualRect(&geo.panel, &pixels) && GetCapture() == hwnd) ReleaseCapture();
    geo.panel = pixels;
    geo.area = host.area.work;
    geo.scale = geo.workScale = host.area.dpi / 96.f;
    geo.radiusDip = 21.f;
    face.confirmed = true;
    style = requested;
    SetPropW(host.owner,L"placing",HANDLE(1));
    if (!face.fits(role) || size_t(pixels.right - pixels.left) * (pixels.bottom - pixels.top) > 16u*1024*1024) {
        hide();
        return false;
    }
    if (!hwnd && !create()) return false;
    SetPropW(host.owner,L"placing",HANDLE(2));
    if (host.requireExclusion && !protectedWindow(hwnd)) {
        auto style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        SetWindowLongPtrW(hwnd,GWL_EXSTYLE,style & ~WS_EX_LAYERED);
        SetWindowLongPtrW(hwnd,GWL_EXSTYLE,style);
        auto enabled = SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE);
        auto e = GetLastError();
        SetPropW(host.owner,L"enabled",HANDLE(UINT_PTR(enabled)));SetPropW(host.owner,L"err",HANDLE(UINT_PTR(e)));
        if(!enabled || !protectedWindow(hwnd)) {
            SetWindowLongPtrW(hwnd,GWL_EXSTYLE,style & ~WS_EX_LAYERED);
            enabled=SetWindowDisplayAffinity(hwnd,WDA_EXCLUDEFROMCAPTURE);
            SetPropW(host.owner,L"nonlayer",HANDLE(UINT_PTR(enabled)));
            SetWindowLongPtrW(hwnd,GWL_EXSTYLE,style);
            SetPropW(host.owner,L"post",HANDLE(UINT_PTR(protectedWindow(hwnd))));
        }
        if (!enabled || !protectedWindow(hwnd)) {
            hide();
            return false;
        }
    }
    visible = true;
    view.show(true);
    if (role == g::Role::Popup) view.key(VK_HOME);
    SetPropW(host.owner,L"placing",HANDLE(3));
    if (!draw()) return false;
    SetPropW(host.owner,L"placing",HANDLE(4));
    if (!IsWindowVisible(hwnd)) ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    return IsWindowVisible(hwnd) != FALSE;
}

void Widgets::Impl::Pane::act(g::Response response)
{
    if (response == g::Response::Close || response == g::Response::PinCalendar) {
        if (role == g::Role::Popup) {
            host.dismiss(true);
            if (response == g::Response::PinCalendar && host.routes.pin) host.routes.pin();
        } else if (host.routes.hide) host.routes.hide(id);
        else hide();
    } else if (response == g::Response::Changed) {
        draw();
        NotifyWinEvent(EVENT_OBJECT_FOCUS, hwnd, OBJID_CLIENT, CHILDID_SELF);
    }
}

LRESULT CALLBACK Widgets::Impl::Pane::procedure(HWND window, UINT msg, WPARAM w, LPARAM l)
{
    Pane* pane = reinterpret_cast<Pane*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        pane = static_cast<Pane*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, LONG_PTR(pane));
        pane->hwnd = window;
    }
    if (!pane) return DefWindowProcW(window, msg, w, l);
    auto& host = pane->host;
    if (msg == WM_NCDESTROY) {
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        pane->hwnd = nullptr;
    } else if (msg == WM_TIMER && pane == &host.calendar) {
        if (host.feed.tick(w)) host.changed();
        return 0;
    } else if (msg == WM_CLOSE) {
        if (pane->visible) pane->act(g::Response::Close);
        return 0;
    } else if (pane->visible && !host.paused) {
        switch (msg) {
        case WM_NCHITTEST: {
            POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            return ScreenToClient(window, &pt) && pane->face.contains(pt) ? HTCLIENT : HTTRANSPARENT;
        }
        case WM_LBUTTONDOWN: {
            SetFocus(window);
            pane->pressed = pane->view.hit(pane->face, {GET_X_LPARAM(l), GET_Y_LPARAM(l)});
            if (pane->pressed.part != g::Part::None) SetCapture(window);
            return 0;
        }
        case WM_LBUTTONUP: {
            if (GetCapture() != window) return 0;
            const auto start = pane->pressed;
            ReleaseCapture();
            const POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            if (start == pane->view.hit(pane->face, point)) pane->act(pane->view.click(pane->face, point));
            return 0;
        }
        case WM_CAPTURECHANGED: pane->pressed = {}; break;
        case WM_MOUSEWHEEL:
            if (pane->role != g::Role::Clock) {
                pane->act(pane->view.key(GET_WHEEL_DELTA_WPARAM(w) > 0 ? VK_PRIOR : VK_NEXT));
                return 0;
            }
            break;
        case WM_KEYDOWN:
            if (w == VK_F4 && !(l & (1LL << 30))) {
                host.retire();
                if (host.routes.stopCapture) host.routes.stopCapture();
            } else pane->act(pane->view.key(w, GetKeyState(VK_SHIFT) < 0));
            return 0;
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
            pane->draw(Reason::Refresh);
            break;
        case WM_ACTIVATE:
            if (pane == &host.calendar && LOWORD(w) == WA_INACTIVE) host.dismiss(false);
            break;
        }
    }
    return DefWindowProcW(window, msg, w, l);
}

Widgets::Widgets() = default;
Widgets::~Widgets() = default;

bool Widgets::create(HWND owner, WidgetRoutes routes)
{
    if (impl || !local(owner)) return false;
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = Impl::Pane::procedure;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = widgetClass;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    auto next = std::make_unique<Impl>();
    next->owner = owner;
    next->routes = std::move(routes);
    if (!next->calendar.create()) return false;
    impl = std::move(next);
    return true;
}

bool Widgets::update(Context ctx, RECT work, unsigned dpi, std::span<const Placement> items,
                     bool topBar, bool suspended, bool requireExclusion)
{
    if (!impl) return false;
    auto& s = *impl;
    if (suspended || !ctx.screen || !dpi || dpi > 960 || IsRectEmpty(&work) || !validLayout(items)) {
        s.suspend();
        return suspended;
    }
    if (s.context.screen != ctx.screen || s.context.topology != ctx.topology ||
        s.area.dpi != dpi || !EqualRect(&s.area.work, &work)) s.suspend();
    else if (s.context.epoch != ctx.epoch) s.retire();
    if (!topBar) s.dismiss(false);
    s.context = ctx;
    s.area = {ctx.screen, work, dpi, {}};
    s.paused = false;
    s.requireExclusion = requireExclusion;
    s.top.show(topBar);
    s.top.takeChange(); // the caller reads time/date in the same update
    std::erase_if(s.panes, [&](const auto& entry) {
        return std::none_of(items.begin(), items.end(), [&](const Placement& p) {
            return p.id == entry.first && p.screen == ctx.screen && p.visible &&
                   p.kind == (entry.second->role == g::Role::Clock ? Surface::Clock : Surface::Calendar);
        });
    });
    bool ok = true;
    for (const auto& p : items) {
        if (!p.visible || p.screen != ctx.screen || p.kind == Surface::TopBar) continue;
        auto& pane = s.panes[p.id];
        if (!pane) pane = std::make_unique<Impl::Pane>(s, p.id,
            p.kind == Surface::Clock ? g::Role::Clock : g::Role::Calendar);
        if (!s.area.contains(p) || !pane->place(s.area.pixels(p), p.style)) {
            pane->hide();
            ok = false;
        }
    }
    if (s.calendar.visible && !s.calendar.draw()) ok = false;
    if (s.panes.empty() && !s.calendar.visible) s.canvas.clear();
    return ok && (!s.feed.subscriptions() || s.timer);
}

bool Widgets::openCalendar(HWND anchor, HWND returnTo)
{
    if (!impl || impl->paused || !local(anchor) || !IsWindowVisible(anchor)) return false;
    auto& s = *impl;
    RECT button{};
    if (!GetWindowRect(anchor, &button)) return false;
    const auto work = s.area.work;
    const auto unit = s.area.dpi / 96.;
    const auto w = std::min(work.right - work.left, std::lround(336 * unit));
    const auto h = std::min(work.bottom - work.top, std::lround(318 * unit));
    const auto gap = std::lround(8 * unit);
    const auto x = std::clamp(button.right - w, work.left, work.right - w);
    const auto below = button.bottom + gap;
    const auto y = std::clamp(below + h <= work.bottom ? below : button.top - h - gap, work.top, work.bottom - h);
    s.returnTo = returnTo;
    if (!s.calendar.place({x, y, x+w, y+h}, Style::Theme)) {
        s.dismiss(false);
        return false;
    }
    SetActiveWindow(s.calendar.hwnd);
    SetFocus(s.calendar.hwnd);
    return s.calendar.visible;
}

void Widgets::dismiss() { if (impl) impl->dismiss(false); }
void Widgets::suspend() { if (impl) impl->suspend(); }
void Widgets::shutdown() { impl.reset(); }
void Widgets::refresh()
{
    if (impl && !impl->paused) {
        impl->feed.refresh();
        impl->changed();
    }
}
bool Widgets::excluded() const
{
    if (!impl || impl->paused) return true;
    if (impl->calendar.visible && !protectedWindow(impl->calendar.hwnd)) return false;
    for (const auto& [id, item] : impl->panes)
        if (item->visible && !protectedWindow(item->hwnd)) return false;
    return true;
}
std::wstring Widgets::time() const { return impl ? impl->top.digits() : std::wstring{}; }
std::wstring Widgets::date() const { return impl ? impl->top.dateLabel() : std::wstring{}; }
HWND Widgets::popup() const { return impl ? impl->calendar.hwnd : nullptr; }
HWND Widgets::window(Id id) const
{
    if (!impl) return nullptr;
    const auto item = impl->panes.find(id);
    return item != impl->panes.end() ? item->second->hwnd : nullptr;
}
unsigned Widgets::subscriptions() const { return impl ? impl->feed.subscriptions() : 0; }

} // namespace vitra::e15
