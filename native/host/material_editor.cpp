// SPDX-License-Identifier: AGPL-3.0-only
// Adapted 2026-12-31 from Lume Desktop, Copyright (C) 2026 Lume 作者
// 1883ecf9f3d69cd0bcfb52edbc2312d6b21b1d6f, native-rebuild/apps/settings-shell/material/
// material_page.cpp (Build) and material_settings.cpp (Preview, CancelPreview,
// ResetGroup). Vitra uses native trackbars and a single staged VgCmd. Only
// Apply commits a profile. The host owns capture and persistent storage.
#include "material_editor.h"
#include <commctrl.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <iterator>

namespace vitra {
namespace {
using Editor = MaterialEditor;
constexpr DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
constexpr DWORD extended = WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_CONTROLPARENT;
enum { Title = 2120, Surface, Lighting, Status, Divider, Label = 2130, Reading = 2140 };

// Lume's integer ticks and pointer-to-member edits preserve decimal steps
// without quantizing unrelated fields when a slider moves.
struct Number {
    const wchar_t* label;
    float VgCmd::*field;
    int decimals, maximum;
    bool clearOnly{};

    int scale() const
    {
        constexpr int powers[]{1, 10, 100, 1000};
        return powers[decimals];
    }
    int ticks(const VgCmd& values) const
    {
        return static_cast<int>(std::lround(double(values.*field) * scale()));
    }
    VgCmd edited(const VgCmd& values, int value) const
    {
        auto next = values;
        next.*field = static_cast<float>(value) / static_cast<float>(scale());
        return next;
    }
    bool enabled(const VgCmd& values) const { return !clearOnly || values.preset != VG_FROST; }
};

constexpr Number rows[]{
    {L"透明度", &VgCmd::transparency, 3, 1000},
    {L"模糊",   &VgCmd::blur,         3, 1000},
    {L"折射",   &VgCmd::refraction,   1, 240, true},
    {L"高光",   &VgCmd::highlight,    3, 1000},
    {L"色散",   &VgCmd::dispersion,   3, 1000, true},
    {L"圆角",   &VgCmd::radius,       1, 640},
};
constexpr int count = static_cast<int>(std::size(rows));
static_assert(Editor::Radius - Editor::Transparency + 1 == count);

VgCmd effectiveProfile(VgCmd profile)
{
    if (profile.preset == VG_FROST) profile.refraction = profile.dispersion = 0.f;
    return profile;
}

LRESULT CALLBACK trackProc(HWND track, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR)
{
    if (msg == WM_LBUTTONDBLCLK || (msg == WM_KEYDOWN && w == VK_DELETE)) {
        SendMessageW(GetParent(track), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(track), STN_DBLCLK),
                     reinterpret_cast<LPARAM>(track));
        return 0;
    }
    return DefSubclassProc(track, msg, w, l);
}
}

bool MaterialEditor::open(HWND owner, const VgCmd& current, const VgCmd& defaults)
{
    if (window) {
        if (!excluded()) {
            close();
            return false;
        }
        SetForegroundWindow(window);
        return true;
    }
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_BAR_CLASSES};
    if (!InitCommonControlsEx(&controls)) return false;
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    wc.lpfnWndProc = proc;
    wc.lpszClassName = className;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    panel = owner;
    original = draft = effectiveProfile(current);
    preset = effectiveProfile(defaults);
    comparing = saving = confirming = false;
    RECT anchor{};
    if (!GetWindowRect(owner, &anchor) ||
        !CreateWindowExW(extended, className, L"Vitra Glass · 材质编辑器", style, anchor.left,
                         anchor.top, 1, 1, owner, nullptr, wc.hInstance, this)) return false;
    if (!SetLayeredWindowAttributes(window, 0, 255, LWA_ALPHA) ||
        !SetWindowDisplayAffinity(window, WDA_EXCLUDEFROMCAPTURE) || !excluded() || !createControls()) {
        close();
        return false;
    }
    layout(GetDpiForWindow(window));
    refresh();
    if (!excluded()) {
        close();
        return false;
    }
    ShowWindow(window, SW_SHOW);
    SetForegroundWindow(window);
    SetFocus(GetDlgItem(window, Transparency));
    return true;
}

void MaterialEditor::close()
{
    if (window) DestroyWindow(window);
}

bool MaterialEditor::visible() const { return window && IsWindowVisible(window); }

bool MaterialEditor::excluded() const
{
    DWORD mode{};
    return window && GetWindowDisplayAffinity(window, &mode) && mode == WDA_EXCLUDEFROMCAPTURE;
}

bool MaterialEditor::createControls()
{
    const auto add = [&](int id, LPCWSTR type, LPCWSTR text, DWORD flags) {
        return CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | flags, 0, 0, 1, 1, window,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    };
    const auto label = [&](int id, LPCWSTR text, DWORD flags = 0) {
        return add(id, L"STATIC", text, SS_CENTERIMAGE | SS_NOPREFIX | flags);
    };
    if (!label(Title, original.preset == VG_FROST ? L"磨砂玻璃" : L"清透玻璃") ||
        !label(Surface, L"基础调节") || !label(Lighting, L"高级调节") || !label(Status, L"") ||
        !add(Divider, L"STATIC", L"", SS_ETCHEDHORZ))
        return false;
    for (int i = 0; i < count; ++i) {
        if (!label(Label + i, rows[i].label, SS_NOTIFY)) return false;
        const auto track = add(Transparency + i, TRACKBAR_CLASSW, rows[i].label, WS_TABSTOP | TBS_NOTICKS);
        if (!track || !SetWindowSubclass(track, trackProc, 1, 0) ||
            !label(Reading + i, L"", SS_NOTIFY | SS_RIGHT)) return false;
        SendMessageW(track, TBM_SETRANGEMAX, FALSE, rows[i].maximum);
        SendMessageW(track, TBM_SETPAGESIZE, 0, rows[i].maximum / 10);
    }
    return add(Compare, L"BUTTON", L"对比原效果(&C)", WS_TABSTOP | BS_AUTOCHECKBOX) &&
           add(Reset, L"BUTTON", L"还原预设(&R)", WS_TABSTOP) &&
           add(Undo, L"BUTTON", L"撤销编辑(&U)", WS_TABSTOP) &&
           add(Cancel, L"BUTTON", L"取消", WS_TABSTOP) &&
           add(Apply, L"BUTTON", L"应用(&A)", WS_TABSTOP | BS_DEFPUSHBUTTON);
}

void MaterialEditor::layout(UINT dpi, const RECT* suggested)
{
    RECT anchor{};
    GetWindowRect(panel, &anchor);
    MONITORINFO monitor{sizeof(monitor)};
    if (!GetMonitorInfoW(MonitorFromRect(suggested ? suggested : &anchor, MONITOR_DEFAULTTONEAREST), &monitor))
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &monitor.rcWork, 0);
    const auto work = monitor.rcWork;
    RECT frame{};
    AdjustWindowRectExForDpi(&frame, style, FALSE, extended, dpi);
    const int borderX = frame.right - frame.left, borderY = frame.bottom - frame.top;
    // Keep all actions visible at high scaling on a small work area.
    const double scale = std::min({dpi / 96., (work.right - work.left - borderX) / 452.,
                                  (work.bottom - work.top - borderY) / 464.});
    const auto px = [scale](int dip) { return static_cast<int>(std::lround(scale * dip)); };
    const int width = px(452) + borderX, height = px(464) + borderY;
    int x = anchor.right + px(18), y = (anchor.top + anchor.bottom - height) / 2;
    if (x + width > work.right) x = anchor.left - px(18) - width;
    if (x < work.left && anchor.top >= work.top + height) {
        x = (anchor.left + anchor.right - width) / 2;
        y = anchor.top - height - px(12);
    }
    if (suggested) { x = suggested->left; y = suggested->top; }
    x = std::clamp<int>(x, work.left, work.right - width);
    y = std::clamp<int>(y, work.top, work.bottom - height);
    SetWindowPos(window, nullptr, x, y, width, height, SWP_NOACTIVATE | SWP_NOZORDER);

    const auto font = [&](int size, int weight) {
        return CreateFontW(-px(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    };
    const auto oldBody = body, oldHeading = heading;
    body = font(14, FW_NORMAL);
    heading = font(17, FW_SEMIBOLD);
    const auto place = [&](int id, int left, int top, int w, int h) {
        const auto child = GetDlgItem(window, id);
        const auto face = id >= Title && id <= Lighting ? heading : body;
        SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(face), FALSE);
        MoveWindow(child, px(left), px(top), px(w), px(h), FALSE);
    };
    place(Title, 22, 12, 225, 32);
    place(Compare, 294, 14, 140, 28);
    place(Divider, 22, 49, 408, 2);
    place(Surface, 22, 54, 402, 26);
    place(Lighting, 22, 216, 402, 26);
    for (int i = 0; i < count; ++i) {
        const int top = 84 + i * 42 + (i < 3 ? 0 : 36);
        place(Label + i, 22, top, 60, 32);
        place(Transparency + i, 82, top + 3, 266, 26);
        place(Reading + i, 352, top, 78, 32);
    }
    place(Status, 22, 370, 410, 32);
    place(Reset, 20, 412, 106, 34);
    place(Undo, 134, 412, 106, 34);
    place(Cancel, 252, 412, 86, 34);
    place(Apply, 346, 412, 86, 34);
    if (oldBody) DeleteObject(oldBody);
    if (oldHeading) DeleteObject(oldHeading);
    RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

bool MaterialEditor::dirty() const
{
    for (const auto& row : rows)
        if (draft.*row.field != original.*row.field) return true;
    return false;
}

void MaterialEditor::refresh()
{
    for (int i = 0; i < count; ++i) {
        const auto& row = rows[i];
        const int ticks = row.ticks(draft);
        const auto slider = GetDlgItem(window, Transparency + i);
        if (SendMessageW(slider, TBM_GETPOS, 0, 0) != ticks)
            SendMessageW(slider, TBM_SETPOS, TRUE, ticks);
        wchar_t text[32]{};
        swprintf_s(text, L"%d.%d%ls", ticks / 10, ticks % 10, row.decimals == 3 ? L"%" : L" DIP");
        SetDlgItemTextW(window, Reading + i, row.enabled(draft) ? text : L"关闭");
        EnableWindow(slider, !saving && row.enabled(draft));
        EnableWindow(GetDlgItem(window, Label + i), row.enabled(draft));
        EnableWindow(GetDlgItem(window, Reading + i), row.enabled(draft));
    }
    CheckDlgButton(window, Compare, comparing ? BST_CHECKED : BST_UNCHECKED);
    for (int id : {Compare, Reset, Cancel, Apply}) EnableWindow(GetDlgItem(window, id), !saving);
    EnableWindow(GetDlgItem(window, Undo), !saving && dirty());
    SetDlgItemTextW(window, Cancel, confirming ? L"放弃更改" : L"取消");
    const auto status = saving ? L"正在应用并保存…" :
        confirming ? L"放弃未应用的更改？再次关闭可放弃，继续调整可保留。" :
        comparing ? L"正在显示原效果，取消勾选可继续预览。" :
        draft.preset == VG_FROST ? L"实时预览 · 磨砂关闭折射与色散 · 双击还原单项" :
                                   L"实时预览 · 双击或按 Delete 还原单项 · Ctrl+Z 撤销编辑";
    SetDlgItemTextW(window, Status, status);
}

void MaterialEditor::preview(bool compare)
{
    confirming = false;
    comparing = compare;
    refresh();
    SendMessageW(panel, changed, 1, 0);
}

void MaterialEditor::command(int id)
{
    if (saving) return;
    switch (id) {
    case Compare:
        preview(IsDlgButtonChecked(window, Compare) == BST_CHECKED);
        break;
    case Reset:
        // Lume's ResetGroup restores just the mapped fields, preserving
        // the host's tint, shadow, edge and command metadata.
        for (const auto& row : rows) draft.*row.field = preset.*row.field;
        draft = effectiveProfile(draft);
        preview();
        break;
    case Undo:
        draft = original;
        if (GetFocus() == GetDlgItem(window, Undo)) SetFocus(GetDlgItem(window, Transparency));
        preview();
        break;
    case Apply:
        saving = true;
        comparing = confirming = false;
        refresh();
        SendMessageW(panel, changed, 2, 0);
        break;
    case Cancel:
        draft = original;
        SendMessageW(panel, changed, 3, 0);
        break;
    }
}

void MaterialEditor::finish(bool success)
{
    if (!window || !saving) return;
    if (success) {
        close();
        return;
    }
    saving = false;
    draft = original;
    refresh();
    SetDlgItemTextW(window, Status, L"应用失败，已恢复原效果。请检查配置后重试。");
    SetFocus(GetDlgItem(window, Transparency));
}

bool MaterialEditor::route(MSG& msg)
{
    if (!window || (msg.hwnd != window && !IsChild(window, msg.hwnd))) return false;
    if (msg.message == WM_KEYDOWN) {
        if (msg.wParam == '3') {
            // Stopping capture stays available while a slider has focus.
            SendMessageW(panel, WM_KEYDOWN, '3', msg.lParam);
            return true;
        }
        if (msg.wParam == VK_ESCAPE || (msg.wParam == 'Z' && GetKeyState(VK_CONTROL) < 0)) {
            command(msg.wParam == VK_ESCAPE ? Cancel : Undo);
            return true;
        }
        if (msg.wParam == VK_RETURN) {
            const int id = GetDlgCtrlID(msg.hwnd);
            command(id == Cancel || id == Reset || id == Undo ? id : Apply);
            return true;
        }
    }
    return IsDialogMessageW(window, &msg) != FALSE;
}

LRESULT CALLBACK MaterialEditor::proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
{
    auto self = reinterpret_cast<MaterialEditor*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        self = static_cast<MaterialEditor*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        self->window = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, msg, w, l);
    switch (msg) {
    case WM_DPICHANGED:
        self->layout(HIWORD(w), reinterpret_cast<RECT*>(l));
        return 0;
    case WM_HSCROLL: {
        const auto track = reinterpret_cast<HWND>(l);
        const int i = GetDlgCtrlID(track) - Transparency;
        if (!self->saving && i >= 0 && i < count && track == GetDlgItem(hwnd, Transparency + i) &&
            rows[i].enabled(self->draft)) {
            const int pos = static_cast<int>(SendMessageW(track, TBM_GETPOS, 0, 0));
            if (pos != rows[i].ticks(self->draft)) {
                self->draft = rows[i].edited(self->draft, pos);
                self->preview();
            }
        }
        return 0;
    }
    case WM_COMMAND: {
        const int id = LOWORD(w);
        if (HIWORD(w) == STN_DBLCLK && !self->saving) {
            const int i = id - (id >= Reading ? Reading : id >= Label ? Label : Transparency);
            if (i >= 0 && i < count && rows[i].enabled(self->draft)) {
                const auto field = rows[i].field;
                self->draft.*field = self->preset.*field;
                self->preview();
            }
        } else if (HIWORD(w) == BN_CLICKED) self->command(id);
        return 0;
    }
    case WM_KEYDOWN:
        if (w == VK_ESCAPE || w == VK_RETURN) self->command(w == VK_ESCAPE ? Cancel : Apply);
        return 0;
    case WM_CLOSE:
        if (!self->saving && self->dirty() && !self->confirming) {
            // Keep the confirmation inside the capture-excluded editor.
            self->confirming = true;
            self->refresh();
            SetFocus(GetDlgItem(hwnd, Cancel));
        } else self->command(Cancel);
        return 0;
    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        self->window = nullptr;
        if (self->body) DeleteObject(self->body);
        if (self->heading) DeleteObject(self->heading);
        self->body = self->heading = nullptr;
        break;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}
} // namespace vitra
