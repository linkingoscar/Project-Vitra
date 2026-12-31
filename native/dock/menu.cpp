#include "menu.h"
#include <windowsx.h>
#include <algorithm>
#include <cmath>

namespace vitra::dock {

bool Menu::create(HWND parent)
{
    owner = parent;
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = proc;
    wc.lpszClassName = L"VitraDockMenu";
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED, wc.lpszClassName,
        L"Vitra Dock", WS_POPUP, 0, 0, 1, 1, parent, nullptr, wc.hInstance, this);
    return window && SetLayeredWindowAttributes(window, 0, 255, LWA_ALPHA);
}

void Menu::show(std::vector<Row> list, int x, int bottom, RECT work, float dpi)
{
    if (list.empty()) return;
    rows = std::move(list);
    current = offset = 0;
    pad = std::lround(8 * dpi);
    line = std::max(1L, std::lround(36 * dpi));
    shown = std::clamp((bottom - int(work.top) - 2 * pad) / line, 1, std::min(10, int(rows.size())));
    const int height = shown * line + 2 * pad;
    const int width = std::min(work.right - work.left, std::lround(304 * dpi));
    if (font) DeleteObject(font);
    font = CreateFontW(-std::lround(14 * dpi), 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH, L"Microsoft YaHei UI");
    auto region = CreateRoundRectRgn(0, 0, width + 1, height + 1, 4 * pad, 4 * pad);
    if (region && !SetWindowRgn(window, region, FALSE)) DeleteObject(region);
    SetWindowPos(window, HWND_TOPMOST, std::clamp<LONG>(x - width / 2, work.left, work.right - width),
                 std::max<LONG>(work.top, bottom - height), width, height, SWP_SHOWWINDOW);
    SetForegroundWindow(window);
    SetFocus(window);
    SetCapture(window);
    InvalidateRect(window, nullptr, FALSE);
}

void Menu::close(bool returnFocus)
{
    if (!window || rows.empty()) return;
    // Hide and release can synchronously deliver focus and capture changes.
    rows.clear();
    ShowWindow(window, SW_HIDE);
    if (GetCapture() == window) ReleaseCapture();
    if (returnFocus && IsWindowVisible(owner)) {
        SetForegroundWindow(owner);
        SetFocus(owner);
    }
}

void Menu::move(int delta)
{
    const int n = int(rows.size());
    current = (current + n + delta) % n;
    offset = std::clamp(offset, current - shown + 1, current);
    InvalidateRect(window, nullptr, FALSE);
}

void Menu::paint()
{
    PAINTSTRUCT ps{};
    HDC dc = BeginPaint(window, &ps);
    RECT r{};
    GetClientRect(window, &r);
    auto old = SelectObject(dc, font);
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(NULL_PEN));
    SetBkMode(dc, TRANSPARENT);
    SetDCBrushColor(dc, RGB(21, 30, 52));
    FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    for (int i = 0; i < shown && i + offset < int(rows.size()); ++i) {
        const auto& row = rows[i + offset];
        RECT text{pad * 2, pad + i * line, r.right - pad * 2, pad + (i + 1) * line};
        if (offset + i == current) {
            SetDCBrushColor(dc, RGB(56, 82, 127));
            RoundRect(dc, pad, text.top, r.right - pad, text.bottom, 2 * pad, 2 * pad);
        }
        SetTextColor(dc, row.action == Action::Quit ? RGB(255, 179, 178) : RGB(239, 247, 255));
        DrawTextW(dc, row.text.c_str(), -1, &text,
                  DT_END_ELLIPSIS | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    }
    if (shown < int(rows.size())) {
        const int y = pad + offset * line * shown / int(rows.size());
        SetDCBrushColor(dc, RGB(148, 203, 242));
        Rectangle(dc, r.right - pad + 1, y, r.right - pad / 2, y + line * shown * shown / int(rows.size()));
    }
    SelectObject(dc, old);
    EndPaint(window, &ps);
}

LRESULT CALLBACK Menu::proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == WM_NCCREATE)
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(
            reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    auto self = reinterpret_cast<Menu*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, w, l);
    auto& m = *self;
    if (msg == WM_DESTROY) {
        if (m.font) DeleteObject(m.font);
        m.window = nullptr;
        return 0;
    }
    if (msg == WM_PAINT) { m.paint(); return 0; }
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_CLOSE) { m.close(true); return 0; }
    if (m.rows.empty()) return DefWindowProcW(hwnd, msg, w, l);
    auto choose = [&] {
        m.chosen = m.rows[m.current];
        m.close(true);
        SendMessageW(m.owner, selected, 0, 0);
    };
    if (msg == WM_KILLFOCUS || msg == WM_CANCELMODE || msg == WM_CAPTURECHANGED) {
        m.close();
        return 0;
    }
    if (msg == WM_KEYDOWN) {
        switch (w) {
        case VK_ESCAPE:
            m.close(true);
            SendMessageW(m.owner, dismissed, 0, 0);
            break;
        case VK_HOME: m.move(-m.current); break;
        case VK_END: m.move(int(m.rows.size()) - 1 - m.current); break;
        case VK_NEXT: m.move(std::min(m.shown, int(m.rows.size()) - 1 - m.current)); break;
        case VK_PRIOR: m.move(-std::min(m.shown, m.current)); break;
        case VK_TAB: m.move(GetKeyState(VK_SHIFT) < 0 ? -1 : 1); break;
        case VK_UP: case VK_LEFT: m.move(-1); break;
        case VK_DOWN: case VK_RIGHT: m.move(1); break;
        case VK_RETURN: case VK_SPACE: choose(); break;
        }
        return 0;
    }
    if (msg == WM_MOUSEWHEEL) { m.move(GET_WHEEL_DELTA_WPARAM(w) > 0 ? -1 : 1); return 0; }
    if (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP || msg == WM_RBUTTONDOWN) {
        RECT r{};
        GetClientRect(hwnd, &r);
        InflateRect(&r, -m.pad, -m.pad);
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        if (PtInRect(&r, p)) {
            const int next = m.offset + (p.y - m.pad) / m.line;
            if (next >= int(m.rows.size())) return 0;
            if (m.current != next) m.move(next - m.current);
            if (msg == WM_LBUTTONUP) choose();
        } else if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN) {
            m.close();
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

} // namespace vitra::dock
