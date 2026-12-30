#include "desktop_chrome.h"
#include "desktop_session.h"

#include <windowsx.h>
#include <wtsapi32.h>
#include <uxtheme.h>

namespace vitra {
namespace {

constexpr auto panelClass = L"VitraDesktopPanel";
constexpr auto visualClass = L"VitraDesktopSurface";
constexpr auto title = L"Vitra Glass";
constexpr UINT ask = WM_APP + 12;
constexpr UINT_PTR checkState = 1;

POINT mouse(LPARAM param) { return {GET_X_LPARAM(param), GET_Y_LPARAM(param)}; }
LONG width(RECT r) { return r.right - r.left; }
LONG height(RECT r) { return r.bottom - r.top; }

bool coversMonitor(RECT monitor)
{
    auto foreground = GetForegroundWindow();
    DWORD pid{};
    GetWindowThreadProcessId(foreground, &pid);
    if (!foreground || pid == GetCurrentProcessId() || foreground == GetShellWindow() ||
        foreground == GetDesktopWindow() || !IsWindowVisible(foreground) || IsIconic(foreground))
        return false;
    wchar_t name[64]{};
    GetClassNameW(foreground, name, ARRAYSIZE(name));
    if (lstrcmpW(name, L"Progman") == 0 || lstrcmpW(name, L"WorkerW") == 0 ||
        lstrcmpW(name, L"Shell_TrayWnd") == 0) return false;
    RECT client{};
    if (!GetClientRect(foreground, &client)) return false;
    MapWindowPoints(foreground, nullptr, reinterpret_cast<POINT*>(&client), 2);
    return client.left <= monitor.left && client.right >= monitor.right &&
           client.top <= monitor.top && client.bottom >= monitor.bottom;
}

bool excluded(HWND window)
{
    DWORD mode{};
    return GetWindowDisplayAffinity(window, &mode) && mode == WDA_EXCLUDEFROMCAPTURE;
}

LRESULT CALLBACK visualProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    if (msg == WM_PAINT) {
        ValidateRect(hwnd, nullptr);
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
    HWND input{}, visual{};
    HMONITOR monitor{};
    RECT screen{}, startRect{};
    POINT down{};
    SIZE current{};
    DesktopView view{};
    std::unique_ptr<DesktopSession> session;
    UINT_PTR epoch{};
    int drag{HTTRANSPARENT};
    bool registered{}, closing{}, prompting{}, locked{}, asleep{}, full{}, live{}, retry{};
    const wchar_t* status = L"纯色 · 采集已关闭";

    bool blocked() const { return locked || asleep || full || closing; }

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

    void place()
    {
        auto& g = view.geometry;
        const auto p = g.panel;
        const auto r = surfaceBounds(g);
        const bool resized = current.cx != width(p) || current.cy != height(p);
        current = {width(p), height(p)};
        constexpr UINT flags = SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER;
        SetWindowPos(input, nullptr, p.left + screen.left, p.top + screen.top, current.cx, current.cy, flags);
        if (resized) {
            auto region = panelRegion(g);
            if (region && !SetWindowRgn(input, region, TRUE)) DeleteObject(region);
        }
        if (visual)
            SetWindowPos(visual, nullptr, r.left + screen.left, r.top + screen.top, width(r), height(r), flags);
        if (session && !session->cancelled()) session->submit(view);
        if (!live && resized) InvalidateRect(input, nullptr, FALSE);
    }

    bool layout()
    {
        stopDrag();
        monitor = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO info{sizeof(info)};
        if (!monitor || !GetMonitorInfoW(monitor, &info)) return false;
        screen = info.rcMonitor;
        OffsetRect(&info.rcWork, -screen.left, -screen.top);
        if (IsRectEmpty(&info.rcWork)) return false;
        view.geometry.layoutArea(info.rcWork, GetDpiForWindow(input) / 96.f);
        current = {};
        place();
        return true;
    }

    void restoreAffinity()
    {
        if (visual) SetWindowDisplayAffinity(visual, WDA_NONE);
        SetWindowDisplayAffinity(input, WDA_NONE);
    }

    void pause(const wchar_t* reason)
    {
        ++epoch;
        retry = false;
        status = reason;
        SetWindowTextW(input, reason);
        stopDrag();
        if (session) session->cancel();
        if (visual) ShowWindow(visual, SW_HIDE);
        live = false;
        SetLayeredWindowAttributes(input, 0, 255, LWA_ALPHA);
        InvalidateRect(input, nullptr, FALSE);
        if (blocked()) ShowWindow(input, SW_HIDE);
    }

    void request(Material material)
    {
        if (blocked() || prompting || IsIconic(input) || !IsWindowVisible(input)) return;
        view.material = material;
        if (session) {
            if (!session->cancelled()) session->submit(view);
            else retry = true; // Re-prompt only after the previous session has completely stopped.
            return;
        }
        if (!visual || !registered) {
            status = L"窗口保护不可用";
            SetWindowTextW(input, !visual ? L"Vitra Glass · Surface unavailable" : L"Vitra Glass · WTS unavailable");
            InvalidateRect(input, nullptr, FALSE);
            return;
        }
        const auto generation = ++epoch;
        prompting = true;
        SetWindowTextW(input, L"Vitra Glass · Consent");
        const int answer = MessageBoxW(input,
            L"允许 Vitra 采集主显示器，为悬浮玻璃实时取景吗？\n\n"
            L"采集范围是整个主屏幕，可能包含其他应用中的敏感内容。画面仅在本机显存中短暂保留，不保存、不上传。"
            L"Windows 可能显示采集边框。\n\n"
            L"选“是”开始本次采集，选“否”保留纯色面板。\n"
            L"拖动移动，滚轮缩放，双击切换清透和磨砂。右键或点击暂停即可停采，Esc 退出。",
            title, MB_YESNO | MB_DEFBUTTON2 | MB_ICONINFORMATION | MB_TOPMOST);
        prompting = false;
        SetWindowTextW(input, title);
        if (blocked() || generation != epoch || answer != IDYES || coversMonitor(screen) ||
            IsIconic(input) || !IsWindowVisible(input)) return;
        // No modal window remains. Both top-level windows must be excluded before constructing WGC.
        if (!SetWindowDisplayAffinity(input, WDA_EXCLUDEFROMCAPTURE) ||
            !SetWindowDisplayAffinity(visual, WDA_EXCLUDEFROMCAPTURE) ||
            !excluded(input) || !excluded(visual)) {
            restoreAffinity();
            pause(L"无法排除自身窗口");
            return;
        }
        try {
            const SIZE size{width(screen), height(screen)};
            session = std::make_unique<DesktopSession>(input, visual, monitor, size, view, epoch);
            status = L"等待桌面首帧";
            SetWindowTextW(input, L"Vitra Glass · Starting");
            InvalidateRect(input, nullptr, FALSE);
        } catch (...) {
            restoreAffinity();
            pause(L"采集启动失败");
        }
    }

    void reconcile()
    {
        if (!session) return;
        if (session->done()) {
            const auto error = session->error();
            if (FAILED(error) && !closing) {
                pause(error == DXGI_ERROR_ACCESS_LOST ? L"桌面采集已中断" :
                      error == E_ACCESSDENIED ? L"系统拒绝采集" :
                      error == E_NOTIMPL ? L"系统不支持采集" : L"采集或图形设备不可用");
            }
            session.reset();
            restoreAffinity();
            if (closing) {
                DestroyWindow(input);
                return;
            }
            InvalidateRect(input, nullptr, FALSE);
            if (retry) {
                retry = false;
                PostMessageW(input, ask, epoch, 0);
            }
            return;
        }
        if (session->cancelled() || blocked()) return;
        if (IsIconic(input) || !IsWindowVisible(input) || (live && !IsWindowVisible(visual))) {
            pause(L"面板已隐藏 · 采集停止");
        } else if (!excluded(input) || !excluded(visual)) {
            pause(L"窗口排除已失效");
        } else if (session->timedOut(GetTickCount64())) {
            pause(L"采集或呈现超时");
        } else if (!live && session->ready()) {
            // Alpha 1 keeps hit testing active. The visual above it is fully click-through.
            if (!SetLayeredWindowAttributes(input, 0, 1, LWA_ALPHA)) {
                pause(L"窗口合成不可用");
                return;
            }
            if (!SetWindowPos(visual, HWND_TOPMOST, 0, 0, 0, 0,
                              SWP_SHOWWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE)) {
                pause(L"窗口合成不可用");
                return;
            }
            live = true;
            SetWindowTextW(input, L"Vitra Glass · Live");
        }
    }

    void restrict(bool& condition, bool value)
    {
        if (condition == value) return;
        condition = value;
        if (value) pause(L"已暂停 · 需要重新授权");
        else if (!blocked()) {
            layout();
            ShowWindow(input, SW_SHOWNOACTIVATE);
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
            paintDesktopSolid(paintBuffer ? buffer : target, current.cx, current.cy, view.geometry.scale,
                              view.geometry.radius(), status, registered && visual && !session);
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

    LRESULT handle(UINT msg, WPARAM w, LPARAM l)
    {
        switch (msg) {
        case WM_PAINT: paint(); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_SHOWWINDOW:
            if (!w && !blocked() && (session || prompting)) pause(L"采集已暂停");
            break;
        case WM_SIZE:
            if (w == SIZE_MINIMIZED && !closing) pause(L"采集已暂停");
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
        case ask:
            if (w == epoch && !session) request(view.material);
            return 0;
        case DesktopSession::changed:
            if (w == epoch || (session && session->done())) reconcile();
            return 0;
        case WM_TIMER:
            if (w == checkState) {
                if (!closing && !prompting) restrict(full, coversMonitor(screen));
                reconcile();
            }
            return 0;
        case WM_WTSSESSION_CHANGE:
            if (w == WTS_SESSION_LOCK || w == WTS_CONSOLE_DISCONNECT || w == WTS_REMOTE_DISCONNECT)
                restrict(locked, true);
            if (w == WTS_SESSION_UNLOCK || w == WTS_CONSOLE_CONNECT || w == WTS_REMOTE_CONNECT)
                restrict(locked, false);
            return 0;
        case WM_POWERBROADCAST:
            if (w == PBT_APMSUSPEND) restrict(asleep, true);
            if (w == PBT_APMRESUMEAUTOMATIC || w == PBT_APMRESUMESUSPEND) restrict(asleep, false);
            return TRUE;
        case WM_SETTINGCHANGE:
            if (w != SPI_SETWORKAREA) break;
            [[fallthrough]];
        case WM_DPICHANGED:
        case WM_DISPLAYCHANGE:
            if (monitor && !closing) {
                pause(L"显示设置已变更");
                layout();
            }
            return 0;
        case WM_CLOSE:
            closing = true;
            pause(L"正在退出");
            if (!session) DestroyWindow(input);
            return 0;
        case WM_DESTROY:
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

int run(HINSTANCE instance, bool solid)
{
    WNDCLASSW wc{};
    wc.hInstance = instance;
    wc.lpfnWndProc = visualProc;
    wc.lpszClassName = visualClass;
    if (!RegisterClassW(&wc)) return 1;
    wc.lpfnWndProc = inputProc;
    wc.lpszClassName = panelClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(101));
    wc.style = CS_DBLCLKS;
    if (!RegisterClassW(&wc)) return 1;

    Panel panel;
    constexpr DWORD top = WS_EX_TOPMOST | WS_EX_LAYERED;
    panel.input = CreateWindowExW(top | WS_EX_APPWINDOW, panelClass, title, WS_POPUP,
        0, 0, 1, 1, nullptr, nullptr, instance, &panel);
    if (!panel.input || !SetLayeredWindowAttributes(panel.input, 0, 255, LWA_ALPHA)) return 1;
    panel.visual = CreateWindowExW(top | WS_EX_NOREDIRECTIONBITMAP | WS_EX_TRANSPARENT |
        WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, visualClass, L"", WS_POPUP,
        0, 0, 1, 1, nullptr, nullptr, instance, nullptr);
    if (panel.visual && !SetLayeredWindowAttributes(panel.visual, 0, 255, LWA_ALPHA)) {
        DestroyWindow(panel.visual);
        panel.visual = nullptr;
    }
    panel.registered = WTSRegisterSessionNotification(panel.input, NOTIFY_FOR_THIS_SESSION) != FALSE;
    if (!panel.layout() || !SetTimer(panel.input, checkState, 200, nullptr)) return 1;
    if (!panel.registered || !panel.visual) panel.status = L"窗口保护不可用";
    ShowWindow(panel.input, SW_SHOWNORMAL);
    UpdateWindow(panel.input);
    if (!solid) PostMessageW(panel.input, ask, panel.epoch, 0);
    MSG msg{};
    int result{};
    while ((result = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return result == -1 ? 1 : int(msg.wParam);
}

} // namespace
} // namespace vitra

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR args, int)
{
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    BufferedPaintInit();
    const int result = vitra::run(instance, lstrcmpiW(args, L"--solid") == 0);
    BufferedPaintUnInit();
    CoUninitialize();
    return result;
}
