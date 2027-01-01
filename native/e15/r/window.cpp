#include "window.h"
#include "theme.h"
#include <windowsx.h>
#include <array>

namespace vitra::e15::r {
namespace {
constexpr wchar_t className[] = L"VitraDesktopLayout";
PCWSTR name(Surface kind) { return kind == Surface::Clock ? L"时钟" : L"月历"; }
PCWSTR finish(Result result)
{
    switch (result) {
    case Result::Accepted: return L"布局已更新";
    case Result::Stale: return L"屏幕或会话已变化，请重新打开";
    case Result::Conflict: return L"布局已有新版本，请重新打开";
    case Result::Blocked: return L"无法应用，请检查屏幕和写入权限";
    default: return L"未能保存，已保留原布局";
    }
}
bool down(int key) { return (GetKeyState(key) & 0x8000) != 0; }

HBRUSH tint(HDC dc, COLORREF color)
{
    SetDCBrushColor(dc, color);
    return static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
}

void box(HDC dc, RECT r, COLORREF face, COLORREF edge, int diameter)
{
    SelectObject(dc, tint(dc, face));
    SelectObject(dc, GetStockObject(DC_PEN));
    SetDCPenColor(dc, edge);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, diameter, diameter);
}
} // namespace

EditorWindow::~EditorWindow() { if (window) close(false); }

HWND EditorWindow::create(HWND owner)
{
    if (window || !editor.active() || !hooks.allocate || !hooks.stopCapture) return nullptr;
    WNDCLASSW wc{};
    wc.lpfnWndProc = dispatch;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = className;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return nullptr;
    priorFocus = GetFocus();
    const int dpi = owner ? int(GetDpiForWindow(owner)) : int(GetDpiForSystem());
    return CreateWindowExW(WS_EX_CONTROLPARENT, className, L"琉境 · 编辑桌面",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
        MulDiv(896, dpi, 96), MulDiv(580, dpi, 96), owner, nullptr, wc.hInstance, this);
}

void EditorWindow::invalidate()
{
    editor.invalidate();
    if (window) close(false);
}

void EditorWindow::close(bool restoreFocus)
{
    const auto focus = priorFocus;
    const bool local = window && GetActiveWindow() == window;
    if (window) DestroyWindow(window);
    if (restoreFocus && local && focus && IsWindowVisible(focus) && IsWindowEnabled(focus) &&
        GetWindowThreadProcessId(focus, nullptr) == GetCurrentThreadId()) SetFocus(focus);
}

int EditorWindow::dip(int value) const { return MulDiv(value, int(GetDpiForWindow(window)), 96); }

void EditorWindow::setFont()
{
    const auto next = CreateFontW(-dip(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, 0, L"Microsoft YaHei UI");
    if (!next) return;
    for (int id = List; id <= Status; ++id)
        SendDlgItemMessageW(window, id, WM_SETFONT, WPARAM(next), TRUE);
    if (font) DeleteObject(font);
    font = next;
}

void EditorWindow::layout()
{
    RECT rc{};
    GetClientRect(window, &rc);
    const int pad = dip(16), gap = dip(8), button = dip(32), side = dip(248);
    const int half = (side - gap) / 2, step = button + gap;
    const int foot = rc.bottom - pad - button;
    const int bottom = foot - gap - dip(48);
    const int listBottom = bottom - 4 * step;
    auto place = [&](int id, int x, int y, int w, int h) {
        MoveWindow(GetDlgItem(window, id), x, y, w, std::max(1, h), TRUE);
    };
    place(List, pad, dip(46), side, listBottom - dip(46));
    for (int i = 0; i < 8; ++i)
        place(Clock + i, pad + (i % 2) * (half + gap), listBottom + gap + i / 2 * step, half, button);
    place(Remove, pad, foot, side, button);
    place(Status, pad, bottom + gap, rc.right - pad * 2, dip(40));
    for (int i = 0; i < 3; ++i)
        place(Undo + i, rc.right - pad - (3 - i) * dip(112), foot, dip(104), button);

    canvas = {pad + side + pad, dip(46), rc.right - pad, bottom};
    if (editor.areas().empty() || IsRectEmpty(&canvas)) return;
    auto bounds = editor.areas().front().work;
    for (const auto& a : editor.areas()) UnionRect(&bounds, &bounds, &a.work);
    const double w = bounds.right - bounds.left, h = bounds.bottom - bounds.top;
    zoom = std::min((canvas.right - canvas.left) / w, (canvas.bottom - canvas.top) / h);
    origin = {std::lround((canvas.left + canvas.right - zoom * w) / 2. - bounds.left * zoom),
              std::lround((canvas.top + canvas.bottom - zoom * h) / 2. - bounds.top * zoom)};
    InvalidateRect(window, nullptr, FALSE);
}

RECT EditorWindow::project(RECT r) const
{
    return {origin.x + std::lround(r.left * zoom), origin.y + std::lround(r.top * zoom),
            origin.x + std::lround(r.right * zoom), origin.y + std::lround(r.bottom * zoom)};
}

POINT EditorWindow::physical(POINT pt) const
{
    return {std::lround((pt.x - origin.x) / zoom), std::lround((pt.y - origin.y) / zoom)};
}

RECT EditorWindow::tile(uint64_t id) const
{
    const auto* p = editor.find(id);
    if (!p || !p->visible || p->kind == Surface::TopBar) return {};
    const auto* a = editor.area(p->screen);
    return a && a->contains(*p) ? project(a->pixels(*p)) : RECT{};
}

void EditorWindow::refresh(PCWSTR notice, bool publish)
{
    if (!window || refreshing) return;
    refreshing = true;
    const auto list = GetDlgItem(window, List);
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    if (!editor.find(selected)) selected = 0;
    for (const auto& item : editor.draft()) {
        if (item.kind == Surface::TopBar) continue;
        if (!selected) selected = item.id;
        const auto* a = editor.area(item.screen);
        std::wstring row = std::wstring(name(item.kind)) + L" " + std::to_wstring(item.id);
        if (!a) row += L" · 离线或隔离";
        else if (!a->contains(item)) row += L" · 需要重置";
        else {
            if (item.locked) row += L" · 已锁定";
            if (!item.visible) row += L" · 隐藏";
            row += L" · " + a->label;
        }
        const auto index = SendMessageW(list, LB_ADDSTRING, 0, LPARAM(row.c_str()));
        if (index >= 0) {
            SendMessageW(list, LB_SETITEMDATA, index, LPARAM(item.id));
            if (selected == item.id) SendMessageW(list, LB_SETCURSEL, index, 0);
        }
    }
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list, nullptr, TRUE);
    const auto* p = editor.find(selected);
    const bool active = editor.active();
    const bool edit = active && p && editor.area(p->screen);
    const bool move = edit && !p->locked;
    const bool room = active && editor.draft().size() < maxPlacements;
    auto enable = [&](int id, bool enabled) {
        const auto child = GetDlgItem(window, id);
        if (enabled != bool(IsWindowEnabled(child))) EnableWindow(child, enabled);
    };
    enable(Clock, room);
    enable(Calendar, room);
    enable(Copy, room && edit);
    enable(Lock, edit);
    enable(Visibility, edit);
    enable(Material, edit);
    enable(Transfer, move && editor.areas().size() > 1);
    enable(Reset, move);
    enable(Remove, move);
    enable(Undo, editor.canUndo());
    enable(Apply, active && editor.dirty());
    SetDlgItemTextW(window, Lock, p && p->locked ? L"解锁" : L"锁定");
    SetDlgItemTextW(window, Visibility, p && !p->visible ? L"显示" : L"隐藏");
    SetDlgItemTextW(window, Material, p && p->style == Style::Solid ? L"改为跟随主题" : L"改为纯色");
    std::wstring status = notice ? notice : (editor.dirty() ? L"预览中 · 应用后保存" : L"选择组件或添加时钟、月历");
    if (edit) {
        status += L"    " + editor.area(p->screen)->label + L"    " +
                  std::to_wstring(std::lround(p->x)) + L", " + std::to_wstring(std::lround(p->y)) +
                  L"    " + std::to_wstring(std::lround(p->width)) + L" × " +
                  std::to_wstring(std::lround(p->height)) + L" DIP    ";
        status += p->style == Style::Theme ? L"跟随主题" : p->style == Style::Solid ? L"纯色" : L"玻璃偏好";
    }
    SetDlgItemTextW(window, Status, status.c_str());
    InvalidateRect(window, nullptr, FALSE);
    refreshing = false;
    if (publish && hooks.preview)
        hooks.preview(editor.context(), active && editor.dirty() ? std::optional(editor.draft()) : std::nullopt);
}

void EditorWindow::paint(HDC dc) const
{
    const int saved = SaveDC(dc);
    RECT rc{};
    GetClientRect(window, &rc);
    const auto& c = theme::colors();
    FillRect(dc, &rc, tint(dc, c.panel));
    if (font) SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, c.accent);
    RECT title{dip(16), 0, canvas.left, canvas.top};
    constexpr UINT line = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX;
    DrawTextW(dc, L"桌面组件", -1, &title, line);
    title.left = canvas.left;
    title.right = canvas.right;
    SetTextColor(dc, c.secondary);
    DrawTextW(dc, L"拖动移动 · 四角缩放 · 方向键移动 · Ctrl 取消吸附 · ＋ / － 缩放", -1, &title, line);
    for (const auto& a : editor.areas()) {
        auto work = project(a.work);
        box(dc, work, c.card, c.outline, c.contrast ? 0 : dip(20));
        InflateRect(&work, -dip(6), -dip(6));
        SetTextColor(dc, c.secondary);
        DrawTextW(dc, a.label.c_str(), -1, &work, DT_BOTTOM | DT_SINGLELINE | DT_RIGHT | DT_NOPREFIX);
    }
    // Draw selected last. Hit testing visits this exact order in reverse.
    for (bool chosen : {false, true}) {
        for (const auto& p : editor.draft()) {
            if ((p.id == selected) != chosen) continue;
            auto r = tile(p.id);
            if (IsRectEmpty(&r)) continue;
            const int state = SaveDC(dc);
            IntersectClipRect(dc, r.left, r.top, r.right, r.bottom);
            const bool solid = p.style == Style::Solid;
            const auto fg = chosen ? GetSysColor(COLOR_HIGHLIGHTTEXT) : solid ? c.panel : c.text;
            const auto bg = chosen ? GetSysColor(COLOR_HIGHLIGHT) : solid ? c.text : c.panel;
            box(dc, r, bg, chosen ? fg : c.accent, c.contrast ? 0 : dip(12));
            SetTextColor(dc, fg);
            const auto text = std::wstring(name(p.kind)) + (p.locked ? L" · 锁定" : solid ? L" · 纯色" : L"");
            DrawTextW(dc, text.c_str(), -1, &r, line | DT_CENTER);
            if (chosen && !p.locked) {
                const auto d = dip(6);
                for (auto x : {r.left, r.right - d})
                    for (auto y : {r.top, r.bottom - d}) {
                        RECT grip{x, y, x + d, y + d};
                        FillRect(dc, &grip, tint(dc, fg));
                    }
            }
            RestoreDC(dc, state);
        }
    }
    RestoreDC(dc, saved);
}

void EditorWindow::press(POINT pt)
{
    const auto items = editor.draft();
    const auto hit = [&](uint64_t id) {
        const auto r = tile(id);
        if (!PtInRect(&r, pt)) return false;
        selected = id;
        const auto* p = editor.find(id);
        const auto rect = editor.area(p->screen)->pixels(*p);
        auto cursor = physical(pt);
        cursor.x = std::clamp(cursor.x, rect.left, rect.right - 1);
        cursor.y = std::clamp(cursor.y, rect.top, rect.bottom - 1);
        // Normalize the handles for very small projected widgets before
        // applying Zen's 28-pixel corner policy.
        const auto grip = std::max(1L, std::min({long(dip(10)), (r.right-r.left)/3, (r.bottom-r.top)/3}));
        const auto unit = [grip](LONG distance) { return distance * 28 / grip; };
        const auto corner = zen::hitCorner({0, 0, unit(r.right - r.left), unit(r.bottom - r.top)},
                                          {unit(pt.x - r.left), unit(pt.y - r.top)});
        SetFocus(window);
        if (editor.begin(id, cursor, corner)) SetCapture(window);
        refresh(nullptr, false);
        return true;
    };
    if (selected && hit(selected)) return;
    for (auto it = items.rbegin(); it != items.rend(); ++it)
        if (hit(it->id)) return;
}

void EditorWindow::action(int control)
{
    if (editor.dragging() || refreshing) return;
    const auto* p = editor.find(selected);
    bool ok = false;
    PCWSTR notice{};
    switch (control) {
    case List: {
        const auto list = GetDlgItem(window, List);
        const auto i = SendMessageW(list, LB_GETCURSEL, 0, 0);
        if (i != LB_ERR) selected = uint64_t(SendMessageW(list, LB_GETITEMDATA, i, 0));
        refresh(nullptr, false);
        return;
    }
    case Clock: case Calendar: case Copy: {
        if (control == Copy && !p) return;
        const auto id = hooks.allocate();
        const auto kind = control == Copy ? p->kind : control == Clock ? Surface::Clock : Surface::Calendar;
        const auto screen = p && editor.area(p->screen) ? p->screen : editor.context().screen;
        ok = editor.add(id, kind, screen, control == Copy ? selected : 0);
        if (ok) selected = id;
        break;
    }
    case Visibility: ok = editor.show(selected); break;
    case Lock: ok = editor.lock(selected); break;
    case Material:
        ok = p && editor.material(selected, p->style == Style::Solid ? Style::Theme : Style::Solid);
        break;
    case Transfer: {
        const auto& screens = editor.areas();
        for (size_t i = 0; p && i < screens.size(); ++i)
            if (screens[i].key == p->screen) {
                ok = editor.transfer(selected, screens[(i + 1) % screens.size()].key);
                break;
            }
        break;
    }
    case Reset:
        ok = editor.reset(selected);
        notice = L"将恢复选中组件的位置、大小、材质和可见性";
        break;
    case Remove:
        ok = editor.remove(selected);
        notice = L"应用后仅移除此实例，保留其他组件和数据";
        break;
    case Undo: refresh(finish(editor.undo())); return;
    case Apply: refresh(finish(editor.apply())); return;
    case Cancel: case IDCANCEL: close(true); return;
    default: return;
    }
    refresh(ok ? notice : L"无法编辑，请检查锁定状态和可用空间");
}

bool EditorWindow::key(WPARAM vk)
{
    if (vk == VK_F4) {
        auto stop = hooks.stopCapture;
        invalidate();
        stop();
        return true;
    }
    if (vk == VK_ESCAPE) {
        close(true);
        return true;
    }
    if (editor.dragging()) return false;
    const bool free = down(VK_CONTROL);
    const int d = free ? 1 : 16;
    bool ok{};
    switch (vk) {
    case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN:
        if (GetFocus() == GetDlgItem(window, List) && !free && (vk == VK_UP || vk == VK_DOWN))
            return false;
        ok = editor.nudge(selected, vk == VK_LEFT ? -d : vk == VK_RIGHT ? d : 0,
                          vk == VK_UP ? -d : vk == VK_DOWN ? d : 0, !free);
        break;
    case VK_ADD: case VK_OEM_PLUS: ok = editor.scale(selected, 110); break;
    case VK_SUBTRACT: case VK_OEM_MINUS: ok = editor.scale(selected, 90); break;
    case VK_DELETE: action(Remove); return true;
    case VK_F3: action(Undo); return true;
    case VK_RETURN:
        if (!free && GetFocus() != window) return false;
        action(Apply);
        return true;
    default: return false;
    }
    refresh(ok ? nullptr : L"请先选择可移动的组件");
    return true;
}

bool EditorWindow::translate(MSG& msg)
{
    if (!window || (msg.hwnd != window && !IsChild(window, msg.hwnd))) return false;
    if (msg.message == WM_KEYDOWN && key(msg.wParam)) return true;
    return IsDialogMessageW(window, &msg) != FALSE;
}

LRESULT EditorWindow::message(UINT msg, WPARAM w, LPARAM l)
{
    switch (msg) {
    case WM_CREATE: {
        const auto instance = GetModuleHandleW(nullptr);
        constexpr PCWSTR labels[] = {L"组件列表", L"添加时钟", L"添加月历", L"复制", L"隐藏",
            L"锁定", L"改为纯色", L"移到下一屏", L"重置此项", L"移除所选组件", L"撤销上次应用", L"应用", L"取消", L""};
        static_assert(std::size(labels) == Status - List + 1);
        for (int id = List; id <= Status; ++id) {
            const auto type = id == List ? L"LISTBOX" : id == Status ? L"STATIC" : L"BUTTON";
            const DWORD style = id == List ? WS_TABSTOP | WS_VSCROLL | WS_BORDER | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT :
                                id == Status ? SS_NOPREFIX : WS_TABSTOP | BS_OWNERDRAW;
            const auto child = CreateWindowExW(0, type, labels[id - List], WS_CHILD | WS_VISIBLE | style,
                0, 0, 1, 1, window, HMENU(INT_PTR(id)), instance, nullptr);
            if (!child) return -1;
        }
        setFont();
        layout();
        refresh(nullptr, false);
        return 0;
    }
    case WM_GETMINMAXINFO:
        reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize = {dip(700), dip(500)};
        return 0;
    case WM_SIZE:
        if (w != SIZE_MINIMIZED) layout();
        return 0;
    case WM_DPICHANGED: {
        SendMessageW(window, WM_CANCELMODE, 0, 0);
        const auto& rect = *reinterpret_cast<const RECT*>(l);
        SetWindowPos(window, nullptr, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                     SWP_NOACTIVATE | SWP_NOZORDER);
        setFont();
        layout();
        return 0;
    }
    case WM_DISPLAYCHANGE: invalidate(); return 0;
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORSTATIC: {
        const auto& c = theme::colors();
        const auto dc = HDC(w);
        const auto face = msg == WM_CTLCOLORLISTBOX ? c.card : c.panel;
        SetTextColor(dc, msg == WM_CTLCOLORLISTBOX ? c.text : c.secondary);
        SetBkColor(dc, face);
        return LRESULT(tint(dc, face));
    }
    case WM_DRAWITEM: {
        const auto& d = *reinterpret_cast<const DRAWITEMSTRUCT*>(l);
        if (d.CtlType != ODT_BUTTON) break;
        const auto& c = theme::colors();
        const auto dc = d.hDC;
        const int saved = SaveDC(dc);
        const bool disabled = (d.itemState & ODS_DISABLED) != 0;
        const bool focused = (d.itemState & ODS_FOCUS) != 0;
        const bool pressed = (d.itemState & ODS_SELECTED) != 0;
        const bool primary = d.CtlID == Apply && !disabled && !c.contrast;
        const auto face = pressed ? c.press : focused ? c.selection : primary ? c.accent : c.card;
        const auto ink = (pressed || focused) && c.contrast ? GetSysColor(COLOR_HIGHLIGHTTEXT) :
            disabled ? c.muted : primary && !pressed && !focused ? c.panel :
            d.CtlID == Remove ? c.destructive : c.text;
        FillRect(dc, &d.rcItem, tint(dc, c.panel));
        box(dc, d.rcItem, face, focused ? c.accent : c.outline, c.contrast ? 0 : dip(16));
        if (font) SelectObject(dc, font);
        SetTextColor(dc, ink);
        SetBkMode(dc, TRANSPARENT);
        RECT text = d.rcItem;
        InflateRect(&text, -dip(4), -dip(3));
        wchar_t label[80]{};
        GetWindowTextW(d.hwndItem, label, ARRAYSIZE(label));
        DrawTextW(dc, label, -1, &text, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        if (focused) DrawFocusRect(dc, &text);
        RestoreDC(dc, saved);
        return TRUE;
    }
    case WM_COMMAND:
        if ((LOWORD(w) == List && HIWORD(w) == LBN_SELCHANGE) ||
            (LOWORD(w) != List && HIWORD(w) == BN_CLICKED)) action(LOWORD(w));
        return 0;
    case WM_KEYDOWN: if (key(w)) return 0; break;
    case WM_LBUTTONDOWN: press({GET_X_LPARAM(l), GET_Y_LPARAM(l)}); return 0;
    case WM_MOUSEMOVE: case WM_LBUTTONUP:
        if (editor.dragging() && GetCapture() == window) {
            const auto old = tile(selected);
            const bool ok = editor.update(physical({GET_X_LPARAM(l), GET_Y_LPARAM(l)}), !down(VK_CONTROL));
            if (msg == WM_LBUTTONUP) {
                editor.end(ok);
                ReleaseCapture();
                refresh(ok ? nullptr : L"目标工作区不可用，已取消移动");
            } else if (ok) {
                const auto now = tile(selected);
                InvalidateRect(window, &old, FALSE);
                InvalidateRect(window, &now, FALSE);
                if (hooks.preview) hooks.preview(editor.context(), editor.draft());
            }
        }
        return 0;
    case WM_CANCELMODE: case WM_CAPTURECHANGED:
        if (editor.dragging()) {
            editor.end(false);
            if (GetCapture() == window) ReleaseCapture();
            refresh();
        }
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PRINTCLIENT: paint(HDC(w)); return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        paint(BeginPaint(window, &ps));
        EndPaint(window, &ps);
        return 0;
    }
    case WM_CLOSE: close(true); return 0;
    case WM_DESTROY:
        editor.cancel();
        if (GetCapture() == window) ReleaseCapture();
        if (hooks.preview) hooks.preview(editor.context(), {});
        return 0;
    case WM_NCDESTROY:
        if (font) DeleteObject(font);
        font = nullptr;
        break;
    }
    return DefWindowProcW(window, msg, w, l);
}

LRESULT CALLBACK EditorWindow::dispatch(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
{
    auto* self = reinterpret_cast<EditorWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        self = static_cast<EditorWindow*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        self->window = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, LONG_PTR(self));
    }
    if (!self) return DefWindowProcW(hwnd, msg, w, l);
    const auto result = self->message(msg, w, l);
    if (msg == WM_NCDESTROY) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        self->window = nullptr;
    }
    return result;
}

} // namespace vitra::e15::r
