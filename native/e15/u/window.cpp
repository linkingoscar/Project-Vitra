#include "internal.h"
#include "theme.h"
#include "design_tokens.h"
#include "lume_dock.h"
#include <commctrl.h>
#include <utility>

namespace vitra::e15::u {
namespace {
using namespace atrium::design;
constexpr PCWSTR className = L"VitraDesktopControls";

void fill(HDC dc, RECT rect, COLORREF color)
{
    SetDCBrushColor(dc, color);
    FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

void place(HWND window, RECT box)
{
    RECT current{};
    if (!(GetWindowLongPtrW(window, GWL_STYLE) & WS_CHILD) &&
        IsWindowVisible(window) && GetWindowRect(window, &current) && EqualRect(&current, &box)) return;
    SetWindowPos(window, nullptr, box.left, box.top, box.right - box.left, box.bottom - box.top,
                 SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW);
}

void updateFont(HFONT& font, int height, int weight)
{
    if (font) DeleteObject(font);
    font = CreateFontW(-height, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH, L"Microsoft YaHei UI");
}
} // namespace

Experience::Impl::~Impl()
{
    release();
    if (panel) DestroyWindow(panel);
    if (bar) DestroyWindow(bar);
    if (font) DeleteObject(font);
    if (heading) DeleteObject(heading);
}

bool Experience::Impl::create(HWND parent)
{
    owner = parent;
    WNDCLASSW wc{};
    wc.lpfnWndProc = procedure;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = className;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    const auto popup = [&](PCWSTR title) {
        // Maintain a redirected surface across hide/show cycles. The host
        // verifies capture exclusion even while these controls are hidden.
        const auto hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED, className, title,
            WS_POPUP | WS_CLIPCHILDREN, 0, 0, 1, 1, parent, nullptr, wc.hInstance, this);
        if (hwnd && !SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA)) {
            DestroyWindow(hwnd);
            return HWND{};
        }
        return hwnd;
    };
    bar = popup(L"琉境顶栏");
    panel = popup(L"桌面与组件");
    return bar && panel;
}

bool Experience::Impl::sync(HWND parent, std::vector<Control>& current, std::vector<Control> next)
{
    // Reuse only the same logical target. A mouse-down on a removed row
    // must never be released over a replacement occupying its old slot.
    for (auto& c : next) {
        for (auto& old : current) {
            if (old.window && old.row.key == c.row.key) {
                c.window = std::exchange(old.window, nullptr);
                c.changed = c.row.text != old.row.text || c.row.enabled != old.row.enabled;
                c.moved = !EqualRect(&c.box, &old.box);
                break;
            }
        }
    }
    bool background = restyle;
    for (const auto& old : current) if (old.window) {
        DestroyWindow(old.window);
        background = true;
    }
    current = std::move(next);
    for (auto& c : current) {
        const bool label = c.row.label();
        if (!c.window) {
            c.window = CreateWindowExW(0, label ? L"STATIC" : L"BUTTON", L"",
                WS_CHILD | (label ? SS_OWNERDRAW : BS_OWNERDRAW | WS_TABSTOP),
                0, 0, 0, 0, parent, reinterpret_cast<HMENU>(INT_PTR(c.row.key.item)),
                GetModuleHandleW(nullptr), nullptr);
            if (!c.window || !SetWindowSubclass(c.window, childProc, 1, DWORD_PTR(this))) {
                if (c.window) DestroyWindow(std::exchange(c.window, nullptr));
                ShowWindow(parent, SW_HIDE);
                return false;
            }
        }
        if (c.changed) {
            SetWindowTextW(c.window, c.row.text.c_str());
            EnableWindow(c.window, c.row.enabled || label);
        }
        if (c.moved) {
            place(c.window, c.box);
            background = true;
        }
        if (restyle || c.changed || c.moved) InvalidateRect(c.window, nullptr, FALSE);
    }
    if (background) InvalidateRect(parent, nullptr, FALSE);
    return true;
}

std::array<COLORREF, 13> Experience::Impl::currentPalette()
{
    const auto& colors = theme::colors();
    return {colors.panel, colors.card, colors.text, colors.secondary,
        colors.muted, colors.track, colors.outline, colors.divider, colors.accent, colors.selection,
        colors.press, colors.destructive, COLORREF(colors.contrast)};
}

void Experience::Impl::renderBar()
{
    const auto next = currentPalette();
    const auto scale = std::clamp(state.dpi, 72u, 768u);
    restyle = palette != next || scale != dpi || !font;
    palette = next;
    if (scale != dpi || !font) {
        dpi = scale;
        updateFont(font, px(14), FW_MEDIUM);
        updateFont(heading, px(17), FW_SEMIBOLD);
    }
    const auto w = state.work;
    const int gap = px(int(kSpaceXs)), pad = px(int(kSpaceS));
    const int width = w.right - w.left - 2 * pad, height = px(int(kRowS));
    if (!visible() || width < px(96) || w.bottom - w.top < height + 2 * pad) {
        ShowWindow(bar, SW_HIDE);
        return;
    }
    auto dc = GetDC(bar);
    const auto saved = SelectObject(dc, font);
    const auto measure = [&](const std::wstring& text) {
        SIZE size{};
        GetTextExtentPoint32W(dc, text.c_str(), int(text.size()), &size);
        return int(size.cx) + 2 * pad;
    };
    std::wstring menu = L"琉境", center = L"控制中心";
    std::wstring time = state.time.empty() ? L"月历" : state.time;
    if (width < measure(menu) + measure(center) + measure(time) + gap * 2) {
        menu = L"V";
        center = L"控制";
    }
    const int first = std::min(width / 4, measure(menu));
    const int last = std::min(width / 3, measure(center));
    int x = width - last;
    std::vector<Control> right;
    const auto add = [&](Item item, std::wstring label, int length) {
        right.push_back({{{item}, std::move(label)}, {x, 0, x + length, height}});
    };
    add(Item::Center, center, last);
    int room = x - first - 2 * gap;
    const int clockWidth = std::min(room, measure(time));
    const auto extra = [&](Item item, const std::wstring& label) {
        if (label.empty()) return;
        const int length = measure(label);
        if (room - clockWidth < length + gap) return;
        x -= length + gap;
        room -= length + gap;
        add(item, label, length);
    };
    extra(Item::Tray, L"托盘");
    extra(Item::Sound, state.sound);
    extra(Item::Network, state.network);
    extra(Item::Power, state.power);
    if (!state.date.empty() && measure(state.date + L"  " + time) <= room)
        time = state.date + L"  " + time;
    const int length = std::min(room, measure(time));
    x -= length + gap;
    add(Item::Calendar, time, length);
    if (!state.app.empty() && x - gap >= measure(menu) + px(44)) menu += L"　" + state.app;
    const int left = std::min(x - gap, measure(menu));
    SelectObject(dc, saved);
    ReleaseDC(bar, dc);
    std::vector<Control> controls{{{{Item::Menu}, menu}, {0, 0, left, height}}};
    controls.insert(controls.end(), right.rbegin(), right.rend());

    const bool sameShape = !restyle && IsWindowVisible(bar) &&
        std::equal(controls.begin(), controls.end(), strip.begin(), strip.end(),
            [](const Control& a, const Control& b) { return EqualRect(&a.box, &b.box); });
    if (!sameShape && !shapeBar(controls, height)) {
        ShowWindow(bar, SW_HIDE);
        return;
    }
    const bool focused = IsChild(bar, GetFocus()) != FALSE;
    if (!sync(bar, strip, std::move(controls))) return;
    place(bar, {w.left + pad, w.top + pad, w.right - pad, w.top + pad + height});
    if (focused && !IsChild(bar, GetFocus())) focus(bar);
}

bool Experience::Impl::shapeBar(const std::vector<Control>& controls, int height)
{
    // A real window region lets gaps pass through even to other processes.
    HRGN region = CreateRectRgn(0, 0, 0, 0);
    if (!region) return false;
    for (const auto& c : controls) {
        const auto b = c.box;
        const int diameter = theme::colors().contrast ? 0 : px(2 * int(kRadiusM));
        auto part = CreateRoundRectRgn(b.left, 0, b.right + 1, height + 1, diameter, diameter);
        const bool ok = part && CombineRgn(region, region, part, RGN_OR) != ERROR;
        if (part) DeleteObject(part);
        if (!ok) {
            DeleteObject(region);
            return false;
        }
    }
    if (!SetWindowRgn(bar, region, FALSE)) {
        DeleteObject(region);
        return false;
    }
    return true;
}

void Experience::Impl::renderPanel(Key focusKey, bool activate)
{
    if (pages.empty() || !available()) return;
    std::wstring title;
    std::vector<Row> list;
    rows(title, list);
    count = int(list.size());
    const int pad = px(int(kSpaceS)), gap = px(int(kSpaceXs));
    RECT area = state.work;
    InflateRect(&area, -pad, -pad);
    RECT anchor{area.right - 2, area.top - 1, area.right, area.top};
    if (IsWindowVisible(bar)) {
        RECT bounds{};
        GetWindowRect(bar, &bounds);
        anchor.bottom = bounds.bottom + gap;
    }
    using namespace lume_dock;
    const auto space = SpaceInsideDock(area, anchor, Edge::Top, 0);
    const int width = std::min<int>(px(364), space.right - space.left);
    const int room = space.bottom - space.top - 2 * pad;
    const int line = std::min(px(int(kRowM)), room / 4);
    if (line < px(24) || width < px(96)) return close(false);
    capacity = std::min(10, room / line - 3);
    auto& offset = pages.back().offset;
    offset = std::min(offset / capacity, (count - 1) / capacity) * capacity;
    const int end = std::min(count, offset + capacity);
    const int height = 2 * pad + (3 + end - offset) * line;
    const auto pos = DockPopupOrigin(space, anchor, Edge::Top, width, height);

    std::vector<Control> controls;
    int y = pad;
    const auto row = [&](Row r) {
        controls.push_back({std::move(r), {pad, y, width - pad, y + line - gap}});
        y += line;
    };
    if (count > capacity)
        title += L"　" + std::to_wstring(1 + offset / capacity) + L" / " +
                 std::to_wstring((count + capacity - 1) / capacity);
    row({{Item::Title}, title});
    for (int i = offset; i < end; ++i) row(std::move(list[i]));
    row({{Item::Status}, message.empty() ? L"Tab 切换　·　Enter 选择　·　Esc 返回" : message});
    const int third = count > capacity ? (width - pad * 2) / 3 : width - pad * 2;
    const auto footer = [&](int index, Item item, PCWSTR label, bool enabled) {
        const int x = pad + index * third;
        controls.push_back({{{item}, label, enabled}, {x, y, x + third - gap, y + line}});
    };
    footer(0, Item::Back, pages.size() > 1 ? L"返回" : L"关闭", true);
    if (count > capacity) {
        footer(1, Item::Prev, L"上页", offset > 0);
        footer(2, Item::Next, L"下页", end < count);
    }
    const bool focused = IsChild(panel, GetFocus()) != FALSE;
    rendering = true;
    const bool ok = sync(panel, buttons, std::move(controls));
    rendering = false;
    if (!ok) return close(false);
    if (buttons.front().changed) SetWindowTextW(panel, title.c_str());
    RECT old{};
    if (restyle || !GetClientRect(panel, &old) || old.right != width || old.bottom != height) {
        const int radius = theme::colors().contrast ? 0 : px(2 * int(kRadiusL));
        auto shape = CreateRoundRectRgn(0, 0, width + 1, height + 1, radius, radius);
        if (shape && !SetWindowRgn(panel, shape, FALSE)) DeleteObject(shape);
    }
    place(panel, {pos.x, pos.y, pos.x + width, pos.y + height});
    if (activate || (focused && (!IsChild(panel, GetFocus()) || !IsWindowEnabled(GetFocus()))))
        focus(panel, focusKey);
}

void Experience::Impl::draw(const DRAWITEMSTRUCT& d) const
{
    const auto& colors = theme::colors();
    const auto item = Item(d.CtlID);
    const bool topBar = GetParent(d.hwndItem) == bar;
    const bool label = d.CtlType == ODT_STATIC;
    const bool focused = GetFocus() == d.hwndItem;
    const bool pressed = (d.itemState & ODS_SELECTED) != 0;
    const auto dc = d.hDC;
    const int saved = SaveDC(dc);
    const auto rect = d.rcItem;
    const bool strong = item == Item::Title || item == Item::Calendar || item == Item::Menu;
    SelectObject(dc, strong && !topBar ? heading : font);
    SetBkMode(dc, TRANSPARENT);
    const bool hover = hovered == d.hwndItem && IsWindowEnabled(d.hwndItem) && !colors.contrast;
    const bool primary = topBar && (item == Item::Menu || item == Item::Center);
    const auto face = pressed ? colors.press : focused || hover ? colors.selection :
        primary && !colors.contrast ? theme::mix(colors.card, colors.accent, 22) : colors.card;
    fill(dc, rect, colors.panel);
    if (!label) {
        SelectObject(dc, GetStockObject(DC_BRUSH));
        SelectObject(dc, GetStockObject(DC_PEN));
        SetDCBrushColor(dc, face);
        SetDCPenColor(dc, focused ? colors.accent : colors.contrast || hover || topBar ?
            colors.outline : theme::mix(face, colors.outline, 68));
        const int curve = colors.contrast ? 0 : px(2 * int(topBar ? kRadiusM : kRadiusS));
        RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, curve, curve);
    }
    auto ink = item == Item::Stop || item == Item::Restore ? colors.destructive :
               item == Item::Status || item == Item::Note ? colors.secondary :
               strong ? colors.accent : colors.text;
    if ((pressed || focused) && colors.contrast) ink = GetSysColor(COLOR_HIGHLIGHTTEXT);
    if (!IsWindowEnabled(d.hwndItem)) ink = colors.muted;
    SetTextColor(dc, ink);
    RECT text = rect;
    InflateRect(&text, -px(topBar ? 4 : 8), 0);
    if (!colors.contrast && !topBar && rect.right > px(180)) {
        if (item == Item::Title) {
            fill(dc, {px(6), px(8), px(9), rect.bottom - px(8)}, colors.accent);
            text.left += px(10);
        } else if (item == Item::Integration || item == Item::Devices || item == Item::Widgets ||
                   item == Item::Screens || item == Item::Welcome || item == Item::Center) {
            RECT mark{rect.right - px(22), 0, rect.right - px(6), rect.bottom};
            DrawTextW(dc, L"›", 1, &mark, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
            text.right = mark.left;
        }
    }
    wchar_t caption[512]{};
    GetWindowTextW(d.hwndItem, caption, ARRAYSIZE(caption));
    UINT format = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX;
    if (topBar || item == Item::Back || item == Item::Prev || item == Item::Next)
        format |= DT_CENTER;
    if (!topBar && !strong) {
        RECT bounds = text;
        DrawTextW(dc, caption, -1, &bounds, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
        if (bounds.right > text.right) format = DT_WORDBREAK | DT_END_ELLIPSIS | DT_NOPREFIX;
    }
    DrawTextW(dc, caption, -1, &text, format);
    if (focused) {
        RECT ring = rect;
        InflateRect(&ring, -px(4), -px(4));
        DrawFocusRect(dc, &ring);
    }
    RestoreDC(dc, saved);
}

bool Experience::Impl::focus(HWND parent, Key key)
{
    HWND first{};
    for (const auto& c : parent == bar ? strip : buttons) {
        if (!c.row.enabled || c.row.label()) continue;
        if (!first) first = c.window;
        if (c.row.key == key) { first = c.window; break; }
    }
    if (!first || !IsWindowVisible(parent)) return false;
    SetFocus(first);
    return GetFocus() == first;
}

bool Experience::Impl::keyDown(HWND child, WPARAM key, LPARAM flags)
{
    const bool repeat = (flags & (1LL << 30)) != 0;
    HWND parent = GetParent(child);
    if (key == VK_F4) {
        if (!repeat) submit(Action::EnterPresentation);
    } else if (key == VK_ESCAPE) {
        if (!repeat && parent == panel) back();
        else if (!repeat) {
            close(false);
            if (available() && barReturn && IsWindowVisible(barReturn) &&
                GetWindowThreadProcessId(barReturn, nullptr) == GetCurrentThreadId()) SetFocus(barReturn);
        }
    } else if (key == VK_RETURN || key == VK_SPACE) {
        if (!repeat) SendMessageW(child, BM_CLICK, 0, 0);
    } else if (parent == panel && (key == VK_PRIOR || key == VK_NEXT)) {
        turn(key == VK_PRIOR ? -1 : 1);
    } else if (key == VK_TAB || key == VK_LEFT || key == VK_RIGHT || key == VK_UP ||
               key == VK_DOWN || key == VK_HOME || key == VK_END) {
        const auto& items = parent == bar ? strip : buttons;
        const int size = int(items.size());
        const bool reverse = key == VK_UP || key == VK_LEFT || key == VK_END ||
                             (key == VK_TAB && GetKeyState(VK_SHIFT) < 0);
        int index = reverse ? 0 : size - 1;
        if (key != VK_HOME && key != VK_END)
            for (int i = 0; i < size; ++i) if (items[i].window == child) index = i;
        for (int i = 0; i < size; ++i) {
            index = (index + size + (reverse ? -1 : 1)) % size;
            if (items[index].row.label() || !items[index].row.enabled) continue;
            SetFocus(items[index].window);
            break;
        }
    } else return false;
    return true;
}

LRESULT CALLBACK Experience::Impl::childProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data)
{
    auto& self = *reinterpret_cast<Impl*>(data);
    if (msg == WM_GETDLGCODE) return DLGC_WANTALLKEYS;
    if (msg == WM_KEYDOWN && self.keyDown(hwnd, w, l)) return 0;
    if (msg == WM_CHAR && (w == VK_SPACE || w == VK_RETURN || w == VK_ESCAPE)) return 0;
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) InvalidateRect(hwnd, nullptr, FALSE);
    if (msg == WM_MOUSEMOVE && hwnd != self.hovered && GetParent(hwnd) && IsWindowEnabled(hwnd)) {
        TRACKMOUSEEVENT event{sizeof(event), TME_LEAVE, hwnd, 0};
        if (TrackMouseEvent(&event)) {
            if (self.hovered) InvalidateRect(self.hovered, nullptr, FALSE);
            self.hovered = hwnd;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    }
    if ((msg == WM_MOUSELEAVE || msg == WM_NCDESTROY) && self.hovered == hwnd) {
        self.hovered = nullptr;
        if (msg == WM_MOUSELEAVE) InvalidateRect(hwnd, nullptr, FALSE);
    }
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(hwnd, childProc, 1);
    return DefSubclassProc(hwnd, msg, w, l);
}

LRESULT CALLBACK Experience::Impl::procedure(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == WM_NCCREATE) {
        const auto cs = reinterpret_cast<CREATESTRUCTW*>(l);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, LONG_PTR(cs->lpCreateParams));
    }
    auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, w, l);
    switch (msg) {
    case WM_COMMAND:
        if (HIWORD(w) == BN_CLICKED && l && self->available() && IsWindowVisible(hwnd)) {
            const auto child = reinterpret_cast<HWND>(l);
            for (const auto& c : hwnd == self->bar ? self->strip : self->buttons) {
                if (child != c.window || !c.row.enabled || c.row.label()) continue;
                if (hwnd == self->bar) {
                    self->close(false);
                    self->returnTo = child;
                }
                self->activate(c.row.key);
                return 0;
            }
        }
        return 0;
    case WM_ACTIVATE:
        if (hwnd == self->panel && LOWORD(w) == WA_INACTIVE && !self->rendering && !self->pages.empty())
            self->close(false);
        if (hwnd == self->bar && LOWORD(w) == WA_INACTIVE && self->pages.empty())
            self->pending.reset();
        break;
    case WM_MOUSEWHEEL:
        if (hwnd == self->panel) self->turn(GET_WHEEL_DELTA_WPARAM(w) < 0 ? 1 : -1);
        return 0;
    case WM_CLOSE:
        if (hwnd == self->panel) self->back();
        else self->submit(Action::Exit);
        return 0;
    case WM_DRAWITEM:
        self->draw(*reinterpret_cast<const DRAWITEMSTRUCT*>(l));
        return TRUE;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        auto dc = BeginPaint(hwnd, &ps);
        fill(dc, ps.rcPaint, theme::colors().panel);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_NCDESTROY:
        if (hwnd == self->bar) self->bar = nullptr;
        if (hwnd == self->panel) self->panel = nullptr;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        break;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}
} // namespace vitra::e15::u
