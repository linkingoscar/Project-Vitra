#include "backdrop.h"
#include "chrome.h"
#include "compositor.h"

#include <windowsx.h>
#include <dwmapi.h>
#include <uxtheme.h>

namespace vitra {
namespace {

constexpr auto windowClass = L"VitraGlassDemo";
constexpr auto surfaceClass = L"VitraSurface";
constexpr DWORD style = WS_OVERLAPPEDWINDOW;
constexpr int firstButton = 100;

RECT outerSize(int w, int h, UINT dpi)
{
    RECT r{0, 0, MulDiv(w, dpi, 96), MulDiv(h, dpi, 96)};
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
    OffsetRect(&r, -r.left, -r.top);
    return r;
}

POINT center(RECT r) { return {(r.left + r.right) / 2, (r.top + r.bottom) / 2}; }
POINT point(LPARAM l) { return {GET_X_LPARAM(l), GET_Y_LPARAM(l)}; }

LPCWSTR cursorFor(int hit)
{
    switch (hit) {
    case HTCAPTION: return IDC_SIZEALL;
    case HTTOP: case HTBOTTOM: return IDC_SIZENS;
    case HTLEFT: case HTRIGHT: return IDC_SIZEWE;
    case HTTOPLEFT: case HTBOTTOMRIGHT: return IDC_SIZENWSE;
    case HTTOPRIGHT: case HTBOTTOMLEFT: return IDC_SIZENESW;
    default: return IDC_ARROW;
    }
}

// A visual-only child lets us hide the entire composition immediately on failure.
// Hit testing and pointer capture live on the underlying canvas.
LRESULT CALLBACK surfaceProc(HWND hwnd, UINT message, WPARAM w, LPARAM l)
{
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT) {
        ValidateRect(hwnd, nullptr);
        return 0;
    }
    return DefWindowProcW(hwnd, message, w, l);
}

struct Demo {
    HWND window{}, surface{}, buttons[buttonCount]{};
    Compositor compositor;
    Backdrop background;
    Geometry geometry;
    Material material{Material::Clear};
    int width{}, height{}, hit{HTTRANSPARENT};
    RECT initial{};
    POINT origin{};
    UINT_PTR serial{};
    HMONITOR monitor{};
    bool running{}, closing{}, visible{}, fallback{}, resizing{};

    bool create(HINSTANCE instance)
    {
        BOOL dark = TRUE;
        DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
        surface = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE,
            surfaceClass, nullptr, WS_CHILD | WS_DISABLED, 0, 0, 0, 0, window, nullptr, instance, nullptr);
        for (int i = 0; i < buttonCount; ++i) {
            buttons[i] = CreateWindowExW(0, L"BUTTON", buttonName(i),
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0, window,
                reinterpret_cast<HMENU>(INT_PTR(firstButton + i)), instance, nullptr);
            if (!buttons[i]) return false;
        }
        if (surface) {
            compositor.start(window, surface);
            running = true;
        }
        layout();
        return true;
    }

    void showSurface(bool show)
    {
        if (visible == show) return;
        visible = show;
        SetWindowPos(surface, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE |
                     (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
        InvalidateRect(window, nullptr, FALSE);
    }

    void refresh()
    {
        InvalidateRect(window, nullptr, FALSE);
        for (auto button : buttons) InvalidateRect(button, nullptr, FALSE);
    }

    void update()
    {
        if (closing || resizing) return;
        ++serial;
        if (!running || !background) fallback = material != Material::Solid;
        if (fallback || material == Material::Solid) {
            showSurface(false);
            InvalidateRect(window, nullptr, FALSE);
            if (!running || fallback) return;
        }
        compositor.submit({geometry, material, background, width, height, monitor, serial});
    }

    void layout()
    {
        if (closing || !buttons[0] || IsIconic(window)) return;
        RECT r{};
        GetClientRect(window, &r);
        if (r.right <= 0 || r.bottom <= 0) return;
        const auto scale = GetDpiForWindow(window) / 96.f;
        const auto display = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
        const bool changed = width != r.right || height != r.bottom || scale != geometry.scale;
        if (!changed && display == monitor) return;
        monitor = display;
        if (changed) {
            cancelDrag();
            width = r.right;
            height = r.bottom;
            geometry.layout(width, height, scale);
            for (int i = 0; i < buttonCount; ++i) {
                const auto b = buttonRect(i, width, height, scale);
                const int w = b.right - b.left, h = b.bottom - b.top;
                MoveWindow(buttons[i], b.left, b.top, w, h, TRUE);
                const auto d = std::lround(24 * scale);
                auto region = CreateRoundRectRgn(0, 0, w + 1, h + 1, d, d);
                if (region && !SetWindowRgn(buttons[i], region, TRUE)) DeleteObject(region);
            }
            if (surface) SetWindowPos(surface, HWND_BOTTOM, 0, 0, width, height, SWP_NOACTIVATE);
        }
        if (resizing) {
            showSurface(false);
            refresh();
            return;
        }
        // Stretch the existing scene during a window resize. Rebuild only once on release.
        if (changed || !background || gridWidth != width || gridHeight != height || gridScale != scale) {
            gridWidth = width;
            gridHeight = height;
            gridScale = scale;
            background.reset();
            if (size_t(width) * height <= 33554432)
                background = std::make_shared<const std::vector<std::uint32_t>>(makeBackdrop(width, height, scale));
        }
        fallback = false;
        update();
        refresh();
    }

    int gridWidth{}, gridHeight{};
    float gridScale{};

    void paint(HDC dc)
    {
        if (background) {
            BITMAPINFO info{};
            auto& h = info.bmiHeader;
            h.biSize = sizeof(h);
            h.biWidth = gridWidth;
            h.biHeight = -gridHeight;
            h.biPlanes = 1;
            h.biBitCount = 32;
            StretchDIBits(dc, 0, 0, width, height, 0, 0, gridWidth, gridHeight, background->data(),
                          &info, DIB_RGB_COLORS, SRCCOPY);
        } else {
            RECT r{0, 0, width, height};
            FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        }
        paintChrome(dc, width, height, geometry.scale, fallback);
        if (!visible) paintSolid(dc, geometry.panel, geometry.radius(), geometry.scale);
    }

    void repaint()
    {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(window, &ps);
        // Keep GDI off the native buttons, but paint underneath the translucent child.
        for (int i = 0; i < buttonCount; ++i) {
            const auto r = buttonRect(i, width, height, geometry.scale);
            auto region = CreateRectRgn(0, 0, 0, 0);
            if (region && GetWindowRgn(buttons[i], region) != ERROR) {
                OffsetRgn(region, r.left, r.top);
                ExtSelectClipRgn(dc, region, RGN_DIFF);
            } else {
                ExcludeClipRect(dc, r.left, r.top, r.right, r.bottom);
            }
            if (region) DeleteObject(region);
        }
        HDC buffer{};
        auto paintBuffer = BeginBufferedPaint(dc, &ps.rcPaint, BPBF_COMPATIBLEBITMAP, nullptr, &buffer);
        paint(paintBuffer ? buffer : dc);
        if (paintBuffer) EndBufferedPaint(paintBuffer, TRUE);
        EndPaint(window, &ps);
    }

    void cancelDrag()
    {
        hit = HTTRANSPARENT;
        if (GetCapture() == window) ReleaseCapture();
    }

    void action(int index)
    {
        cancelDrag();
        if (index == 3) geometry.reset();
        else {
            material = static_cast<Material>(index);
            fallback = false;
        }
        update();
        refresh();
    }

    bool key(WPARAM vk)
    {
        if (vk == VK_ESCAPE) return PostMessageW(window, WM_CLOSE, 0, 0) != 0;
        if (vk >= '1' && vk <= '3') action(int(vk - '1'));
        else if (vk == 'R' || vk == VK_HOME) action(3);
        else if (vk == VK_OEM_PLUS || vk == VK_ADD || vk == VK_OEM_MINUS || vk == VK_SUBTRACT) {
            geometry.zoom(center(geometry.panel), vk == VK_OEM_PLUS || vk == VK_ADD ? 1.1f : 1 / 1.1f);
            update();
        } else if (vk >= VK_LEFT && vk <= VK_DOWN) {
            const int step = std::lround(10 * geometry.scale);
            const int dx = vk == VK_LEFT ? -step : vk == VK_RIGHT ? step : 0;
            const int dy = vk == VK_UP ? -step : vk == VK_DOWN ? step : 0;
            geometry.drag(geometry.panel, GetKeyState(VK_SHIFT) < 0 ? HTBOTTOMRIGHT : HTCAPTION, dx, dy);
            update();
        } else if (vk == VK_TAB) {
            HWND next = GetNextDlgTabItem(window, GetFocus() == window ? nullptr : GetFocus(), GetKeyState(VK_SHIFT) < 0);
            if (next) SetFocus(next);
        } else if (vk == VK_RETURN && IsChild(window, GetFocus())) {
            SendMessageW(GetFocus(), BM_CLICK, 0, 0);
        } else return false;
        return true;
    }

    LRESULT handle(UINT msg, WPARAM w, LPARAM l)
    {
        switch (msg) {
        case WM_CREATE:
            return create(reinterpret_cast<CREATESTRUCTW*>(l)->hInstance) ? 0 : -1;
        case WM_GETMINMAXINFO: {
            const auto minimum = outerSize(620, 380, GetDpiForWindow(window));
            reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize = {minimum.right, minimum.bottom};
            return 0;
        }
        case WM_DPICHANGED: {
            const RECT& r = *reinterpret_cast<RECT*>(l);
            SetWindowPos(window, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                         SWP_NOACTIVATE | SWP_NOZORDER);
            layout();
            return 0;
        }
        case WM_SIZING:
            resizing = true;
            break;
        case WM_EXITSIZEMOVE:
            if (resizing) {
                resizing = false;
                monitor = nullptr;
            }
            layout();
            return 0;
        case WM_DISPLAYCHANGE:
            monitor = nullptr;
            layout();
            return 0;
        case WM_SIZE:
        case WM_MOVE:
            layout();
            return 0;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT:
            repaint();
            return 0;
        case WM_PRINT:
            if (!(l & PRF_CLIENT)) break;
            [[fallthrough]];
        case WM_PRINTCLIENT:
            paint(reinterpret_cast<HDC>(w));
            return 0;
        case WM_DRAWITEM: {
            const auto& item = *reinterpret_cast<DRAWITEMSTRUCT*>(l);
            if (item.CtlType != ODT_BUTTON) break;
            paintButton(item.hDC, item.rcItem, int(item.CtlID) - firstButton,
                        fallback ? 2 : int(material), geometry.scale,
                        (item.itemState & ODS_SELECTED) != 0, (item.itemState & ODS_FOCUS) != 0);
            return TRUE;
        }
        case WM_COMMAND:
            if (HIWORD(w) == BN_CLICKED && LOWORD(w) >= firstButton && LOWORD(w) < firstButton + buttonCount) {
                action(LOWORD(w) - firstButton);
                return 0;
            }
            break;
        case WM_SETCURSOR:
            if (LOWORD(l) == HTCLIENT && reinterpret_cast<HWND>(w) == window) {
                POINT p{};
                GetCursorPos(&p);
                ScreenToClient(window, &p);
                SetCursor(LoadCursorW(nullptr, cursorFor(geometry.hit(p))));
                return TRUE;
            }
            break;
        case WM_LBUTTONDOWN:
            hit = geometry.hit(point(l));
            if (hit != HTTRANSPARENT) {
                initial = geometry.panel;
                origin = point(l);
                SetFocus(window);
                SetCapture(window);
            }
            return 0;
        case WM_MOUSEMOVE:
            if (hit != HTTRANSPARENT && GetCapture() == window) {
                const auto p = point(l);
                geometry.drag(initial, hit, p.x - origin.x, p.y - origin.y);
                update();
            }
            return 0;
        case WM_LBUTTONUP:
        case WM_CANCELMODE:
            cancelDrag();
            return 0;
        case WM_CAPTURECHANGED:
            hit = HTTRANSPARENT;
            return 0;
        case WM_LBUTTONDBLCLK:
            if (geometry.hit(point(l)) != HTTRANSPARENT) action(3);
            return 0;
        case WM_MOUSEWHEEL: {
            auto p = point(l);
            ScreenToClient(window, &p);
            if (hit == HTTRANSPARENT && geometry.hit(p) != HTTRANSPARENT) {
                geometry.zoom(p, std::pow(1.1f, GET_WHEEL_DELTA_WPARAM(w) / float(WHEEL_DELTA)));
                update();
            }
            return 0;
        }
        case Compositor::presented:
            if (w == serial && !closing && !resizing && material != Material::Solid) {
                fallback = !l;
                showSurface(!fallback);
                if (fallback) refresh();
            }
            return 0;
        case Compositor::stopped:
            running = false;
            if (closing) DestroyWindow(window);
            else {
                update();
                refresh();
            }
            return 0;
        case WM_CLOSE:
            // Keep dispatching messages while DXGI releases the composition target.
            closing = true;
            cancelDrag();
            ShowWindow(window, SW_HIDE);
            if (running) compositor.stop();
            else DestroyWindow(window);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(window, msg, w, l);
    }
};

LRESULT CALLBACK windowProc(HWND hwnd, UINT message, WPARAM w, LPARAM l)
{
    auto demo = reinterpret_cast<Demo*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        demo = static_cast<Demo*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        demo->window = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(demo));
    }
    if (!demo) return DefWindowProcW(hwnd, message, w, l);
    try {
        return demo->handle(message, w, l);
    } catch (...) {
        if (message == WM_CREATE) return -1;
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
        return 0;
    }
}

int run(HINSTANCE instance, int show, bool solid)
{
    WNDCLASSW wc{};
    wc.hInstance = instance;
    wc.lpfnWndProc = surfaceProc;
    wc.lpszClassName = surfaceClass;
    if (!RegisterClassW(&wc)) return 1;
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = windowProc;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(101));
    wc.lpszClassName = windowClass;
    if (!RegisterClassW(&wc)) return 1;
    RECT area{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    const auto size = outerSize(1040, 650, GetDpiForSystem());
    const int w = std::min(size.right, area.right - area.left);
    const int h = std::min(size.bottom, area.bottom - area.top);
    Demo demo;
    if (solid) demo.material = Material::Solid;
    const auto hwnd = CreateWindowExW(0, windowClass, L"Vitra Glass Demo", style,
        center(area).x - w / 2, center(area).y - h / 2, w, h, nullptr, nullptr, instance, &demo);
    if (!hwnd) return 1;
    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);
    MSG msg{};
    int result{};
    while ((result = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        if (msg.message == WM_KEYDOWN && demo.key(msg.wParam)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return result == -1 ? 1 : int(msg.wParam);
}

} // namespace
} // namespace vitra

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR args, int show)
{
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    BufferedPaintInit();
    const int status = vitra::run(instance, show, lstrcmpiW(args, L"--solid") == 0);
    BufferedPaintUnInit();
    CoUninitialize();
    return status;
}
