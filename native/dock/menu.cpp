#include "menu.h"
#include "visuals.h"
#include <windowsx.h>
#include <algorithm>
#include <cmath>

namespace vitra::dock {
namespace {
constexpr UINT_PTR glide = 44;
}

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

void Menu::show(std::vector<Row> items, int x, int bottom, RECT work, float dpi)
{
    const auto box = menu_layout::place(work, x, bottom, dpi, int(items.size()));
    if (!box.shown) { close(); return; }
    KillTimer(window, glide);
    rows = std::move(items);
    list.reset(int(rows.size()), box);
    prefix.clear();
    pressed = pointerY = -1;
    pad = box.pad;
    const auto& bounds = box.bounds;
    const int height = bounds.bottom - bounds.top;
    const int width = bounds.right - bounds.left;
    HIGHCONTRASTW contrast{sizeof(contrast)};
    highContrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
                   (contrast.dwFlags & HCF_HIGHCONTRASTON);
    BOOL enabled{};
    reduced = !SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) || !enabled;
    if (font) DeleteObject(font);
    font = CreateFontW(-MulDiv(14, list.line, 36), 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH, L"Microsoft YaHei UI");
    auto region = CreateRoundRectRgn(0, 0, width + 1, height + 1, 4 * pad, 4 * pad);
    if (region && !SetWindowRgn(window, region, FALSE)) DeleteObject(region);
    SetWindowPos(window, HWND_TOPMOST, bounds.left, bounds.top, width, height, SWP_SHOWWINDOW);
    SetForegroundWindow(window);
    SetFocus(window);
    SetCapture(window);
    InvalidateRect(window, nullptr, FALSE);
}

void Menu::close(bool returnFocus)
{
    if (!window || rows.empty()) return;
    // Hide and release can synchronously deliver focus and capture changes.
    KillTimer(window, glide);
    rows.clear();
    list = {};
    pressed = pointerY = -1;
    prefix.clear();
    ShowWindow(window, SW_HIDE);
    if (GetCapture() == window) ReleaseCapture();
    if (returnFocus && IsWindowVisible(owner)) {
        SetForegroundWindow(owner);
        SetFocus(owner);
    }
}

void Menu::animate(bool moving)
{
    if (!moving) KillTimer(window, glide);
    else if (!SetTimer(window, glide, 16, nullptr)) list.reveal();
    InvalidateRect(window, nullptr, FALSE);
}

void Menu::select(int index)
{
    pressed = pointerY = -1;
    list.select(index);
    animate(false);
}

void Menu::type(wchar_t key)
{
    if (key <= L' ' || key == 0x7f) return;
    const auto now = GetTickCount64();
    if (now - typed > 900 || prefix.size() >= 63) prefix.clear();
    typed = now;
    const auto find = [&](int start) {
        for (int i = 0; i < list.count; ++i) {
            const int index = (start + i) % list.count;
            const auto& row = rows[index];
            if (row.action != Action::Select || row.text.size() < prefix.size()) continue;
            if (CompareStringOrdinal(row.text.data(), int(prefix.size()), prefix.data(), int(prefix.size()), TRUE)
                == CSTR_EQUAL) {
                select(index);
                return true;
            }
        }
        return false;
    };
    prefix.push_back(key);
    if (find(list.current + (prefix.size() == 1 ? 1 : 0))) return;
    // Repeated initials cycle through matching applications.
    prefix.assign(1, key);
    if (!find(list.current + 1)) prefix.clear();
}

void Menu::paint()
{
    PAINTSTRUCT ps{};
    HDC dc = BeginPaint(window, &ps);
    RECT r{};
    GetClientRect(window, &r);
    const int saved = SaveDC(dc);
    if (font) SelectObject(dc, font);
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(NULL_PEN));
    SetBkMode(dc, TRANSPARENT);
    namespace palette = vitra::visuals::palette;
    SetDCBrushColor(dc, highContrast ? GetSysColor(COLOR_MENU) : palette::mist);
    FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    if (!highContrast) {
        SelectObject(dc, GetStockObject(DC_PEN));
        SetDCPenColor(dc, palette::outline);
        RoundRect(dc, 0, 0, r.right, r.bottom, 4 * pad, 4 * pad);
        SelectObject(dc, GetStockObject(NULL_PEN));
    }
    IntersectClipRect(dc, 0, pad, r.right, r.bottom - pad);
    const int offset = list.offset();
    const int first = list.hit(0);
    for (int i = first; i >= 0 && i < list.count && i <= first + list.shown; ++i) {
        const auto& row = rows[i];
        const int top = pad + i * list.line - offset;
        RECT text{pad * 2, top, r.right - pad * 2, top + list.line};
        if (i == list.current) {
            SetDCBrushColor(dc, highContrast ? GetSysColor(COLOR_HIGHLIGHT) : palette::selection);
            RoundRect(dc, pad, text.top, r.right - pad, text.bottom, 2 * pad, 2 * pad);
        }
        const auto ink = row.action == Action::Quit ? palette::destructive :
                         i == list.current || row.action == Action::MaterialEditor ? palette::accent : palette::text;
        SetTextColor(dc, highContrast ? GetSysColor(i == list.current ? COLOR_HIGHLIGHTTEXT : COLOR_MENUTEXT) : ink);
        DrawTextW(dc, row.text.c_str(), -1, &text,
                  DT_END_ELLIPSIS | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    }
    if (list.scroll.Scrolls()) {
        const int height = list.shown * list.line;
        const int thumb = std::clamp(height * list.shown / list.count, std::min(height, 2 * pad), height);
        const int y = pad + MulDiv(offset, height - thumb, int(list.scroll.Max()));
        SetDCBrushColor(dc, highContrast ? GetSysColor(COLOR_MENUTEXT) : palette::accent);
        Rectangle(dc, r.right - pad + 1, y, r.right - pad / 2, y + thumb);
    }
    RestoreDC(dc, saved);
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
        KillTimer(hwnd, glide);
        if (m.font) DeleteObject(m.font);
        m.font = nullptr;
        m.window = nullptr;
        return 0;
    }
    if (msg == WM_PAINT) { m.paint(); return 0; }
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_CLOSE) { m.close(true); return 0; }
    if (m.rows.empty()) return DefWindowProcW(hwnd, msg, w, l);
    auto choose = [&] {
        m.chosen = m.rows[m.list.current];
        m.close(true);
        SendMessageW(m.owner, selected, 0, 0);
    };
    if (msg == WM_KILLFOCUS || msg == WM_CANCELMODE || msg == WM_CAPTURECHANGED) {
        m.close();
        return 0;
    }
    if (msg == WM_KEYDOWN) {
        const int i = m.list.current;
        if (w == VK_TAB || (w >= VK_PRIOR && w <= VK_DOWN)) m.prefix.clear();
        switch (w) {
        case VK_ESCAPE:
            m.close(true);
            SendMessageW(m.owner, dismissed, 0, 0);
            break;
        case VK_HOME: m.select(0); break;
        case VK_END: m.select(m.list.count - 1); break;
        case VK_NEXT: m.select(std::min(i + m.list.shown, m.list.count - 1)); break;
        case VK_PRIOR: m.select(std::max(i - m.list.shown, 0)); break;
        case VK_TAB: m.select(i + (GetKeyState(VK_SHIFT) < 0 ? -1 : 1)); break;
        case VK_UP: case VK_LEFT: m.select(i - 1); break;
        case VK_DOWN: case VK_RIGHT: m.select(i + 1); break;
        case VK_RETURN: case VK_SPACE: if (!(l & (1LL << 30))) choose(); break;
        default: break;
        }
        return 0;
    }
    if (msg == WM_CHAR) { m.type(wchar_t(w)); return 0; }
    if (msg == WM_MOUSEWHEEL) {
        m.prefix.clear();
        m.pressed = m.pointerY = -1;
        UINT lines = 3;
        SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
        m.animate(m.list.wheel(GET_WHEEL_DELTA_WPARAM(w), lines, double(GetTickCount64()), m.reduced));
        return 0;
    }
    if (msg == WM_TIMER && w == glide) {
        const bool moving = m.list.scroll.Step(double(GetTickCount64()));
        if (const int index = m.list.hit(m.pointerY); index >= 0 && index < m.list.count)
            m.list.current = index;
        m.animate(moving);
        return 0;
    }
    if (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP || msg == WM_RBUTTONDOWN) {
        RECT r{};
        GetClientRect(hwnd, &r);
        InflateRect(&r, -m.pad, -m.pad);
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        if (PtInRect(&r, p)) {
            const int next = m.list.hit(p.y - m.pad);
            if (next < 0 || next >= m.list.count) return 0;
            m.pointerY = p.y - m.pad;
            if (m.list.current != next) {
                m.list.current = next;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            if (msg == WM_LBUTTONDOWN) m.pressed = next;
            if (msg == WM_LBUTTONUP) {
                const int pressed = m.pressed;
                m.pressed = -1;
                if (pressed == next) choose();
            }
        } else if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN) {
            m.close();
        } else {
            m.pointerY = -1;
            if (msg == WM_LBUTTONUP) m.pressed = -1;
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

} // namespace vitra::dock
