#include "menu.h"
#include "visuals.h"
#include <uxtheme.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>

namespace vitra::dock {
namespace {
constexpr UINT_PTR glide = 44;

COLORREF noticeInk(const theme::Colors& colors)
{
    if (colors.contrast) {
        const auto gray = GetSysColor(COLOR_GRAYTEXT);
        const auto menu = GetSysColor(COLOR_MENU);
        return std::abs(theme::luminance(gray) - theme::luminance(menu)) < 96
             ? GetSysColor(COLOR_MENUTEXT) : gray;
    }
    const auto gray = BYTE(std::lround(theme::luminance(colors.secondary)));
    return RGB(gray, gray, gray);
}

size_t shortcutOffset(const Row& row)
{
    // Do not interpret application or window titles as keyboard bindings.
    switch (row.action) {
    case Action::Clear: case Action::Frost: case Action::Pause:
    case Action::MaterialEditor: case Action::UndoMaterial:
    case Action::Presentation: case Action::RetryGlass:
        return row.text.rfind(L"     ");
    default:
        return std::wstring::npos;
    }
}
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

void Menu::show(std::vector<Row> items, int x, int y, RECT work, float dpi,
                std::optional<lume_dock::Edge> dockEdge)
{
    choice.reset();
    if (!++opening) ++opening;
    const auto box = menu_layout::place(work, x, y, dpi, int(items.size()), dockEdge);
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
    // An asynchronous tray reply refreshes the already captured popup.
    // Recapturing it can send WM_CAPTURECHANGED and close the replacement.
    if (GetCapture() != window) SetCapture(window);
    InvalidateRect(window, nullptr, FALSE);
}

bool Menu::hasTrayRows() const
{
    // The ordinary V menu has a zero-valued link into the organizer.
    // Only an actual tray page holds generation-bound commands.
    return std::any_of(rows.begin(), rows.end(),
        [](const Row& row) { return row.action == Action::Tray && row.value != 0; });
}

void Menu::close(bool returnFocus)
{
    choice.reset();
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

void Menu::select(int index, int step)
{
    pressed = pointerY = -1;
    for (int n = 0; n < list.count; ++n) {
        index = (index + list.count) % list.count;
        if (rows[index].enabled) {
            list.select(index);
            animate(false);
            return;
        }
        index += step;
    }
}

void Menu::page(int step)
{
    pressed = pointerY = -1;
    const int target = std::clamp(list.current + step * list.shown, 0, list.count - 1);
    // Page movement stops at an end, even when the final rows are notices.
    for (int i = target; i >= 0 && i < list.count; i += step)
        if (rows[i].enabled) return select(i);
    for (int i = target; i != list.current; i -= step)
        if (rows[i].enabled) return select(i);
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
            if (!row.enabled || row.action != Action::Select || row.text.size() < prefix.size()) continue;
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

void Menu::paint(HDC dc, RECT r) const
{
    const int saved = SaveDC(dc);
    if (font) SelectObject(dc, font);
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(NULL_PEN));
    SetBkMode(dc, TRANSPARENT);
    const auto& c = theme::colors();
    const bool highContrast = c.contrast;
    SetDCBrushColor(dc, highContrast ? GetSysColor(COLOR_MENU) : c.panel);
    FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    if (!highContrast && pad > 0 && r.right > 1 && r.bottom > 1) {
        using namespace visuals;
        Graphics g(dc);
        g.SetPageUnit(UnitPixel);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        const RectF panel(.5f, .5f, float(r.right - 1), float(r.bottom - 1));
        box(g, panel, 2.f * pad, brush(c.card), brush(c.panel));
        edge(g, panel, 2.f * pad, brush(c.outline), 1.f);
        line(g, 2.f * pad, 2.f, r.right - 2.f * pad, 2.f, 1.f, ink(0xffffff, c.dim ? 36 : 211));
    }
    IntersectClipRect(dc, 0, pad, r.right, r.bottom - pad);
    const int offset = list.offset();
    const int first = list.hit(0);
    for (int i = first; i >= 0 && i < list.count && i <= first + list.shown; ++i) {
        const auto& row = rows[i];
        const int top = pad + i * list.line - offset;
        RECT text{pad * 2, top, r.right - pad * 2, top + list.line};
        const bool active = row.enabled && i == list.current;
        if (active) {
            SetDCBrushColor(dc, highContrast ? GetSysColor(COLOR_HIGHLIGHT) :
                                  pressed == i ? c.press : c.selection);
            RoundRect(dc, pad, text.top, r.right - pad, text.bottom, 2 * pad, 2 * pad);
            if (!highContrast) {
                SetDCBrushColor(dc, c.accent);
                RoundRect(dc, pad + 1, top + list.line / 4, pad + 1 + std::max(2, pad / 3),
                          top + list.line * 3 / 4, pad / 2, pad / 2);
            }
        }
        const auto ink = !row.enabled ? noticeInk(c) :
                         highContrast ? GetSysColor(active ? COLOR_HIGHLIGHTTEXT : COLOR_MENUTEXT) :
                         row.action == Action::Quit ? c.destructive :
                         active || row.action == Action::MaterialEditor ? c.accent : c.text;
        SetTextColor(dc, ink);
        constexpr UINT flags = DT_END_ELLIPSIS | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX;
        const auto suffix = row.enabled && text.right - text.left > list.line * 4
                          ? shortcutOffset(row) : std::wstring::npos;
        if (suffix != std::wstring::npos) {
            RECT key{text.right - list.line, text.top, text.right, text.bottom};
            text.right = key.left - pad;
            if (!highContrast) {
                SetDCBrushColor(dc, i == list.current ? c.card : c.panel);
                RoundRect(dc, key.left, key.top + pad, key.right, key.bottom - pad, pad, pad);
                SetTextColor(dc, i == list.current ? c.accent : c.secondary);
            }
            DrawTextW(dc, row.text.c_str() + suffix + 5, -1, &key, flags | DT_CENTER);
            if (!highContrast) SetTextColor(dc, ink);
        }
        DrawTextW(dc, row.text.c_str(), suffix == std::wstring::npos ? -1 : int(suffix), &text, flags);
    }
    if (list.scroll.Scrolls()) {
        const int height = list.shown * list.line;
        const int thumb = std::clamp(height * list.shown / list.count, std::min(height, 2 * pad), height);
        const int y = pad + MulDiv(offset, height - thumb, int(list.scroll.Max()));
        SetDCBrushColor(dc, highContrast ? GetSysColor(COLOR_MENUTEXT) : c.accent);
        Rectangle(dc, r.right - pad + 1, y, r.right - pad / 2, y + thumb);
    }
    RestoreDC(dc, saved);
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
    if (msg == WM_PAINT || msg == WM_PRINTCLIENT) {
        RECT area{};
        GetClientRect(hwnd, &area);
        if (msg == WM_PRINTCLIENT) {
            // Keep application and window titles on the owning UI thread.
            if (w && InSendMessageEx(nullptr) == ISMEX_NOSEND) m.paint(reinterpret_cast<HDC>(w), area);
            return 0;
        }
        PAINTSTRUCT ps{};
        const auto target = BeginPaint(hwnd, &ps);
        HDC buffer{};
        const auto paint = BeginBufferedPaint(target, &area, BPBF_COMPATIBLEBITMAP, nullptr, &buffer);
        m.paint(paint ? buffer : target, area);
        if (paint) EndBufferedPaint(paint, TRUE);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_SETTINGCHANGE || msg == WM_SYSCOLORCHANGE) {
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_CLOSE) { m.close(true); return 0; }
    if (m.rows.empty()) return DefWindowProcW(hwnd, msg, w, l);
    auto choose = [&] {
        // The physical row under the pointer (or an initial status line) can
        // be inert. Never redirect its click or Enter to a nearby command.
        if (!m.rows[m.list.current].enabled) return;
        const auto ticket = m.opening;
        auto command = std::move(m.rows[m.list.current]);
        m.close(true);
        if (m.opening != ticket) return; // Focus restoration reopened the menu.
        m.choice = std::move(command);
        SendMessageW(m.owner, selected, ticket, 0);
        m.choice.reset();
    };
    if (msg == WM_KILLFOCUS || msg == WM_CANCELMODE || msg == WM_CAPTURECHANGED) {
        m.close();
        return 0;
    }
    if (msg == WM_KEYDOWN) {
        const int i = m.list.current;
        if (w == VK_TAB || (w >= VK_PRIOR && w <= VK_DOWN)) m.prefix.clear();
        switch (w) {
        case VK_F2: case VK_F3: case VK_F4: case VK_F5:
            if (!(l & (1LL << 30))) {
                m.close(true);
                SendMessageW(m.owner, dismissed, 0, 0);
                SendMessageW(m.owner, WM_KEYDOWN, w, l);
            }
            break;
        case VK_ESCAPE:
            m.close(true);
            SendMessageW(m.owner, dismissed, 0, 0);
            break;
        case VK_HOME: m.select(0); break;
        case VK_END: m.select(m.list.count - 1, -1); break;
        case VK_NEXT: m.page(1); break;
        case VK_PRIOR: m.page(-1); break;
        case VK_TAB:
            if (GetKeyState(VK_SHIFT) < 0) m.select(i - 1, -1);
            else m.select(i + 1);
            break;
        case VK_UP: case VK_LEFT: m.select(i - 1, -1); break;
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
        if (const int index = m.list.hit(m.pointerY); index >= 0 && index < m.list.count) {
            m.list.current = index;
            if (!m.rows[index].enabled) m.pressed = m.pointerY = -1;
        }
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
            if (!m.rows[next].enabled) {
                m.pressed = m.pointerY = -1;
                return 0;
            }
            if (msg == WM_LBUTTONDOWN) {
                m.pressed = next;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            if (msg == WM_LBUTTONUP) {
                const int pressed = m.pressed;
                m.pressed = -1;
                if (pressed == next) choose();
            }
        } else if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN) {
            m.close();
        } else {
            m.pointerY = -1;
            if (msg == WM_LBUTTONUP && m.pressed >= 0) {
                m.pressed = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

} // namespace vitra::dock
