// SPDX-License-Identifier: AGPL-3.0-only
// Adapted from Lume Desktop, Copyright (C) 2026 Lume 作者
// 1883ecf9f3d69cd0bcfb52edbc2312d6b21b1d6f, native-rebuild/apps/settings-shell/
// material/material_page.cpp, material/material_settings.cpp, dock/dock_page.cpp,
// ui/navigation.h, ui/settings_rows.cpp and ui/settings_canvas.cpp. Keep Lume's
// per-field slider, reset, page and preview semantics. Vitra owns persistence.
#include "settings_paint.h"
#include <dwmapi.h>
#include <uxtheme.h>
#include <iterator>
#include <string>

namespace vitra {
using namespace settings;
namespace {
constexpr DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
constexpr DWORD extended = WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_CONTROLPARENT;
constexpr VgDockStyle dockDefaults = VG_DOCK_STYLE_DEFAULT;

// Lume SideItems restricted to the two local settings pages.
struct SideItem { int page; PCWSTR title; };
constexpr SideItem pages[]{{Editor::MaterialPage, L"玻璃材质"}, {Editor::DockPage, L"Dock 设置"}};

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
    bool enabled(const VgCmd& values) const
    {
        if (clearOnly && values.preset == VG_FROST) return false;
        return field != &VgCmd::dispersion || (values.blur < .25f && values.refraction > 0);
    }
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

struct Slider {
    PCWSTR label;
    uint32_t VgDockStyle::*field;
    int minValue, maxValue;
    int row;
};

constexpr Slider sliders[]{
    {L"图标大小", &VgDockStyle::icon_dip, 32, 64, 1},
    {L"图标间距", &VgDockStyle::spacing, 8, 28, 2},
    {L"边缘距离", &VgDockStyle::margin, 4, 48, 3},
    {L"动画强度", &VgDockStyle::intensity, 0, 100, 6},
};
constexpr int sliderCount = static_cast<int>(std::size(sliders));
static_assert(Editor::Intensity - Editor::IconSize + 1 == sliderCount);

// DockPage::ResetFields resets this page only, leaving optical edits intact.
template<class... Fields>
void resetFields(VgDockStyle& next, Fields... fields)
{
    ((next.*fields = dockDefaults.*fields), ...);
}

void setText(HWND parent, int id, PCWSTR text)
{
    wchar_t previous[128]{};
    GetDlgItemTextW(parent, id, previous, ARRAYSIZE(previous));
    if (lstrcmpW(text, previous)) SetDlgItemTextW(parent, id, text);
}
} // namespace

bool MaterialEditor::open(HWND owner, const VgCmd& current, const VgCmd& defaults,
                          const VgDockStyle* dock, bool capturing, bool preferDock)
{
    if (window) {
        if (live && !excluded()) {
            close();
            return false;
        }
        SetForegroundWindow(window);
        return true;
    }
    if (!capturing && !dock) return false;
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_BAR_CLASSES};
    if (!InitCommonControlsEx(&controls)) return false;
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = proc;
    wc.lpszClassName = className;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    panel = owner;
    live = capturing;
    hasDock = dock != nullptr;
    dockPage = !live || (hasDock && preferDock);
    original = draft = effectiveProfile(current);
    preset = effectiveProfile(defaults);
    draftStyle = savedStyle = dock ? *dock : dockDefaults;
    comparing = saving = confirming = false;
    RECT anchor{};
    if (!GetWindowRect(owner, &anchor) ||
        !CreateWindowExW(extended, className, L"琉境 · 设置", style, anchor.left,
                         anchor.top, 1, 1, owner, nullptr, wc.hInstance, this)) return false;
    GdiplusStartupInput options;
    if (GdiplusStartup(&graphics, &options, nullptr) != Ok) graphics = 0;
    const bool layered = SetLayeredWindowAttributes(window, 0, 255, LWA_ALPHA) != FALSE;
    const bool protectedWindow = SetWindowDisplayAffinity(window, WDA_EXCLUDEFROMCAPTURE) && excluded();
    if (!layered || (live && !protectedWindow) || !createControls()) {
        close();
        return false;
    }
    const auto corners = DWMWCP_ROUND;
    DwmSetWindowAttribute(window, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
    layout(GetDpiForWindow(window));
    visit(dockPage);
    if (live && !excluded()) {
        close();
        return false;
    }
    ShowWindow(window, SW_SHOW);
    SetForegroundWindow(window);
    SetFocus(GetDlgItem(window, dockPage ? IconSize : Transparency));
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
    const auto add = [&](int id, LPCWSTR type, LPCWSTR text, DWORD flags) -> HWND {
        const auto child = CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | flags,
            0, 0, 1, 1, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
        if (!child || !SetWindowSubclass(child, controlProc, 1, reinterpret_cast<DWORD_PTR>(this))) return nullptr;
        return child;
    };
    const auto label = [&](int id, LPCWSTR text, DWORD flags = 0) {
        return add(id, L"STATIC", text, SS_CENTERIMAGE | SS_NOPREFIX | flags);
    };
    if (!label(Brand, L"琉境") || !label(Product, L"V I T R A") ||
        !label(Session, live ? L"正在采集" : L"纯色模式") ||
        !label(Hint, live ? L"按 3 停止采集" : L"桌面采集已关闭") ||
        !label(Title, L"") || !label(PresetTag, preset.preset == VG_FROST ? L"磨砂" : L"清透", SS_CENTER) ||
        !label(GroupA, L"") || !label(GroupB, L"") || !label(Feedback, L"")) return false;
    for (const auto& page : pages)
        if ((hasDock || page.page == MaterialPage) &&
            !add(page.page, L"BUTTON", page.title, BS_AUTORADIOBUTTON |
                 (page.page == MaterialPage ? WS_GROUP | WS_TABSTOP : 0))) return false;
    if (!add(Compare, L"BUTTON", L"对比原效果", WS_GROUP | WS_TABSTOP | BS_AUTOCHECKBOX)) return false;

    const auto slider = [&](int id, int index, PCWSTR text, int low, int high) {
        const auto track = add(id, TRACKBAR_CLASSW, text, WS_TABSTOP | WS_GROUP | TBS_NOTICKS);
        if (!track || !label(Label + index, text, SS_NOTIFY) ||
            !label(Reading + index, L"", SS_NOTIFY | SS_RIGHT)) return false;
        SendMessageW(track, TBM_SETRANGEMIN, FALSE, low);
        SendMessageW(track, TBM_SETRANGEMAX, FALSE, high);
        SendMessageW(track, TBM_SETPAGESIZE, 0, std::max(1, (high - low) / 10));
        return true;
    };
    for (int i = 0; i < count; ++i)
        if (!slider(Transparency + i, i, rows[i].label, 0, rows[i].maximum)) return false;
    if (hasDock) {
        const auto choice = [&](int id, std::initializer_list<PCWSTR> texts) {
            int index = 0;
            for (const auto text : texts) {
                if (!add(id + index, L"BUTTON", text,
                         BS_AUTORADIOBUTTON | (!index ? WS_GROUP | WS_TABSTOP : 0))) return false;
                ++index;
            }
            return true;
        };
        if (!label(Alignment, L"对齐方式") || !choice(AlignCenter, {L"居中", L"靠左", L"靠右"})) return false;
        for (int i = 0; i < sliderCount; ++i) {
            const auto& s = sliders[i];
            if (IconSize + i == Intensity &&
                (!label(Appearance, L"外观主题") || !choice(ThemeLight, {L"琉光", L"夜幕", L"跟随系统"})))
                return false;
            if (!slider(IconSize + i, count + i, s.label, s.minValue, s.maxValue)) return false;
        }
        if (!label(EdgeLabel, L"停靠边缘") || !choice(EdgeBottom, {L"底部", L"顶部", L"左侧", L"右侧"}) ||
            !label(Behavior, L"多窗口交互") || !choice(Cycle, {L"点击轮换", L"点击列表", L"悬停缩略图"})) return false;
        if (!label(Visibility, L"自动隐藏") || !choice(Always, {L"始终显示", L"自动隐藏", L"最大化时隐藏"})) return false;
    }
    return add(Reset, L"BUTTON", L"还原本页", WS_TABSTOP | WS_GROUP) &&
           add(Undo, L"BUTTON", L"撤销编辑", WS_TABSTOP) &&
           add(Cancel, L"BUTTON", L"取消", WS_TABSTOP) &&
           add(Apply, L"BUTTON", L"应用", WS_TABSTOP | BS_DEFPUSHBUTTON);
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
    scale = std::min({dpi / 96.f, (work.right - work.left - borderX) / float(width),
                      (work.bottom - work.top - borderY) / float(height)});
    if (hasDock && !suggested) {
        const float above = (anchor.top - work.top - borderY - 16.f) / height;
        if (above >= scale * .8f) scale = std::min(scale, above);
    }
    scale = std::max(.1f, scale);
    const auto px = [&](int dip) { return static_cast<int>(std::lround(scale * dip)); };
    const int cx = px(width) + borderX, cy = px(height) + borderY;
    int x = anchor.right + px(16), y = (anchor.top + anchor.bottom - cy) / 2;
    if (x + cx > work.right) x = anchor.left - px(16) - cx;
    if (hasDock) {
        x = (anchor.left + anchor.right - cx) / 2;
        y = anchor.top - cy - px(10);
    }
    if (suggested) { x = suggested->left; y = suggested->top; }
    x = std::clamp<int>(x, work.left, std::max(work.left, work.right - cx));
    y = std::clamp<int>(y, work.top, std::max(work.top, work.bottom - cy));
    SetWindowPos(window, nullptr, x, y, cx, cy, SWP_NOACTIVATE | SWP_NOZORDER);

    const auto font = [&](int size, int weight) {
        return CreateFontW(-px(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    };
    const HFONT old[]{body, heading, title, captionFont};
    body = font(14, FW_NORMAL);
    heading = font(15, FW_SEMIBOLD);
    title = font(23, FW_BOLD);
    captionFont = font(13, FW_NORMAL);
    const auto place = [&](int id, int x0, int y0, int w, int h, HFONT face = nullptr) {
        if (auto child = GetDlgItem(window, id)) {
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(face ? face : body), FALSE);
            MoveWindow(child, px(x0), px(y0), px(w), px(h), FALSE);
        }
    };
    place(Brand, 71, 15, 96, 31, title);
    place(Product, 72, 43, 95, 20, captionFont);
    place(MaterialPage, 14, 96, 150, 46, heading);
    place(DockPage, 14, 150, 150, 46, heading);
    place(Session, 43, 477, 124, 26, heading);
    place(Hint, 23, 503, 147, 24, captionFont);
    place(Title, left + 2, 16, 119, 42, title);
    place(PresetTag, left + 115, 24, 60, 27, captionFont);
    place(Compare, right - 150, 19, 150, 36);
    place(GroupA, left + 4, 68, 410, 24, heading);
    place(GroupB, left + 4, rowTop(dockPage ? 5 : 3, dockPage) - 32, 410, 24, heading);
    const auto placeSlider = [&](int id, int index, int row, bool dock) {
        const int top = rowTop(row, dock) + (rowHeight(dock) - 36) / 2;
        place(Label + index, left + 19, top, 101, 36);
        place(id, 330, top, 276, 36);
        place(Reading + index, 610, top, 84, 36);
    };
    for (int i = 0; i < count; ++i) placeSlider(Transparency + i, i, i, false);
    if (hasDock) {
        for (int i = 0; i < sliderCount; ++i)
            placeSlider(IconSize + i, count + i, sliders[i].row, true);
        const auto choice = [&](int label, int first, int row, int items = 3) {
            const int top = rowTop(row, true) + (rowHeight(true) - 36) / 2;
            place(label, left + 19, top, 101, 36);
            const int step = 357 / items;
            for (int i = 0; i < items; ++i) place(first + i, 338 + i * step, top + 2, step - 1, 32);
        };
        choice(Alignment, AlignCenter, 0);
        choice(EdgeLabel, EdgeBottom, 4, 4);
        choice(Appearance, ThemeLight, 5);
        choice(Visibility, Always, 7);
        choice(Behavior, Cycle, 8);
    }
    place(Feedback, left + 3, 455, right - left - 4, 21, captionFont);
    place(Reset, left, 492, 94, 40);
    place(Undo, left + 98, 492, 94, 40);
    place(Cancel, right - 196, 492, 90, 40);
    place(Apply, right - 98, 492, 98, 40, heading);
    for (const auto f : old) if (f) DeleteObject(f);
    makeCanvas();
}

void MaterialEditor::releaseCanvas()
{
    if (background && prior) SelectObject(background, prior);
    if (canvas) DeleteObject(canvas);
    if (background) DeleteDC(background);
    canvas = nullptr;
    background = nullptr;
    prior = nullptr;
}

void MaterialEditor::refreshTheme()
{
    if (window && body && (canvasDark != theme::dark() || canvasContrast != theme::colors().contrast))
        makeCanvas();
}

void MaterialEditor::setStatus(const wchar_t* message)
{
    if (window && !live && !saving && !confirming && !dirty() && message && *message)
        setText(window, Feedback, message);
}

void MaterialEditor::makeCanvas()
{
    releaseCanvas();
    const auto& c = theme::colors();
    canvasDark = c.dim;
    canvasContrast = c.contrast;
    const BOOL darkTitle = canvasDark && !canvasContrast;
    const COLORREF tint = canvasContrast ? DWMWA_COLOR_DEFAULT : c.panel;
    const COLORREF titleColor = canvasContrast ? DWMWA_COLOR_DEFAULT : c.text;
    DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkTitle, sizeof(darkTitle));
    DwmSetWindowAttribute(window, DWMWA_TEXT_COLOR, &titleColor, sizeof(titleColor));
    DwmSetWindowAttribute(window, DWMWA_CAPTION_COLOR, &tint, sizeof(tint));
    RECT r{};
    GetClientRect(window, &r);
    if (graphics && !canvasContrast && r.right > 0 && r.bottom > 0) {
        HDC screen = GetDC(window);
        if (screen) {
            background = CreateCompatibleDC(screen);
            canvas = CreateCompatibleBitmap(screen, r.right, r.bottom);
            if (background && canvas) prior = SelectObject(background, canvas);
            ReleaseDC(window, screen);
        }
        if (prior) {
            {
                Graphics g(background);
                setup(g, scale);
                backdrop(g, dockPage, live);
            }
            const int size = int(std::lround(40 * scale));
            auto icon = reinterpret_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101),
                                                          IMAGE_ICON, size, size, LR_SHARED));
            if (icon) DrawIconEx(background, int(21 * scale), int(20 * scale), icon, size, size, 0,
                                 nullptr, DI_NORMAL);
        } else releaseCanvas();
    }
    RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

void MaterialEditor::paintControl(HWND control, HDC target) const
{
    RECT r{};
    GetClientRect(control, &r);
    if (r.right <= 0 || r.bottom <= 0) return;
    const int id = GetDlgCtrlID(control);
    POINT offset{};
    MapWindowPoints(control, window, &offset, 1);
    HDC buffer{};
    const auto paint = BeginBufferedPaint(target, &r, BPBF_COMPATIBLEBITMAP, nullptr, &buffer);
    const auto dc = paint ? buffer : target;
    const auto save = SaveDC(dc);
    BitBlt(dc, 0, 0, r.right, r.bottom, background, offset.x, offset.y, SRCCOPY);
    const bool focus = control == GetFocus() && !(SendMessageW(window, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS);
    const bool hot = control == hovered && IsWindowEnabled(control);
    const bool nav = id == MaterialPage || id == DockPage;
    const bool themeChoice = id >= ThemeLight && id <= ThemeSystem;
    const bool selectable = nav || themeChoice || (id >= EdgeBottom && id <= EdgeRight) ||
                            (id >= Cycle && id <= Thumbnails) || id == Compare || id == Apply || id == Reset || id == Cancel || id == Undo ||
                            (id >= AlignCenter && id <= AlignRight) || (id >= Always && id <= Avoid);
    const bool reading = id >= Reading && id < Reading + count + sliderCount;
    const auto& c = theme::colors();
    COLORREF color = IsWindowEnabled(control) ? c.text : c.muted;
    {
        Graphics g(dc);
        setup(g, scale);
        const float w = r.right / scale, h = r.bottom / scale;
        if (trackId(id)) slider(g, control, w, h, scale, hot);
        else if (selectable) color = button(g, control, id, w, h, hot);
        else if (id == PresetTag) {
            box(g, {0, 0, w - 1, h - 1}, 11, brush(c.card), brush(c.selection));
            color = c.accent;
        } else if (id == Feedback || id == Product || id == Hint || id == GroupA || id == GroupB)
            color = c.secondary;
        else if (reading && IsWindowEnabled(control)) color = c.accent;
        if (focus) edge(g, {1, 1, w - 2, h - 2}, 9, brush(c.accent), 1.8f);
    }
    if (!trackId(id)) {
        wchar_t text[128]{};
        GetWindowTextW(control, text, ARRAYSIZE(text));
        SetTextColor(dc, color);
        SetBkMode(dc, TRANSPARENT);
        const auto font = reinterpret_cast<HFONT>(SendMessageW(control, WM_GETFONT, 0, 0));
        if (font) SelectObject(dc, font);
        UINT flags = DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS;
        if (nav) r.left = LONG(48 * scale);
        else if (id == Compare) r.left = LONG(10 * scale);
        else if (selectable || id == PresetTag) {
            if (themeChoice) r.left = LONG(20 * scale);
            flags |= DT_CENTER;
        }
        else if (reading) flags |= DT_RIGHT;
        DrawTextW(dc, text, -1, &r, flags);
    }
    RestoreDC(dc, save);
    if (paint) EndBufferedPaint(paint, TRUE);
}

void MaterialEditor::paint(HDC dc, bool print) const
{
    RECT r{};
    GetClientRect(window, &r);
    if (background) BitBlt(dc, 0, 0, r.right, r.bottom, background, 0, 0, SRCCOPY);
    else FillRect(dc, &r, GetSysColorBrush(COLOR_BTNFACE));
    if (!print) return;
    // Compose only the settings client and its native children into the
    // caller's DC. Leave display affinity untouched.
    for (auto child = GetWindow(window, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        if (!IsWindowVisible(child)) continue;
        RECT box{};
        GetWindowRect(child, &box);
        MapWindowPoints(nullptr, window, reinterpret_cast<POINT*>(&box), 2);
        const auto saved = SaveDC(dc);
        SetViewportOrgEx(dc, box.left, box.top, nullptr);
        if (background) paintControl(child, dc);
        else SendMessageW(child, WM_PRINT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT | PRF_ERASEBKGND);
        RestoreDC(dc, saved);
    }
}

void MaterialEditor::visit(bool showDock)
{
    if ((showDock && !hasDock) || (!showDock && !live)) return;
    const bool changedPage = dockPage != showDock;
    dockPage = showDock;
    setText(window, Title, pages[dockPage ? 1 : 0].title);
    setText(window, GroupA, dockPage ? L"布局与图标" : L"基础调节");
    setText(window, GroupB, dockPage ? L"外观与动效" : L"高级调节");
    const auto show = [&](int id, bool visible) {
        ShowWindow(GetDlgItem(window, id), visible ? SW_SHOWNOACTIVATE : SW_HIDE);
    };
    show(PresetTag, !dockPage);
    for (int i = 0; i < count; ++i) {
        show(Label + i, !dockPage);
        show(Transparency + i, !dockPage);
        show(Reading + i, !dockPage);
    }
    if (hasDock) {
        show(Alignment, dockPage);
        show(Appearance, dockPage);
        show(Visibility, dockPage);
        show(EdgeLabel, dockPage);
        show(Behavior, dockPage);
        for (int i = EdgeBottom; i <= EdgeRight; ++i) show(i, dockPage);
        for (int i = 0; i < 3; ++i) {
            show(AlignCenter + i, dockPage);
            show(ThemeLight + i, dockPage);
            show(Always + i, dockPage);
            show(Cycle + i, dockPage);
        }
        for (int i = 0; i < sliderCount; ++i) {
            show(Label + count + i, dockPage);
            show(IconSize + i, dockPage);
            show(Reading + count + i, dockPage);
        }
    }
    if (changedPage) {
        SetWindowPos(GetDlgItem(window, GroupB), nullptr, LONG((left + 4) * scale),
                     LONG((rowTop(dockPage ? 5 : 3, dockPage) - 32) * scale), 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        makeCanvas();
    }
    refresh();
}

bool MaterialEditor::dirty() const
{
    for (const auto& row : rows)
        if (draft.*row.field != original.*row.field) return true;
    for (const auto& s : sliders)
        if (draftStyle.*s.field != savedStyle.*s.field) return true;
    return draftStyle.alignment != savedStyle.alignment || draftStyle.visibility != savedStyle.visibility ||
           draftStyle.theme != savedStyle.theme || draftStyle.edge != savedStyle.edge ||
           draftStyle.window_behavior != savedStyle.window_behavior;
}

void MaterialEditor::refresh()
{
    const auto enable = [&](int id, bool available) {
        const auto control = GetDlgItem(window, id);
        if (control && !!IsWindowEnabled(control) != available) EnableWindow(control, available);
    };
    const auto slider = [&](int id, int index, int ticks, PCWSTR value, bool available) {
        const auto control = GetDlgItem(window, id);
        if (SendMessageW(control, TBM_GETPOS, 0, 0) != ticks)
            SendMessageW(control, TBM_SETPOS, TRUE, ticks);
        setText(window, Reading + index, available ? value : L"关闭");
        enable(id, !saving && available);
        enable(Label + index, available);
        enable(Reading + index, available);
    };
    for (int i = 0; i < count; ++i) {
        const auto& row = rows[i];
        const int ticks = row.ticks(draft);
        wchar_t text[32]{};
        swprintf_s(text, L"%d.%d%ls", ticks / 10, ticks % 10, row.decimals == 3 ? L"%" : L" DIP");
        slider(Transparency + i, i, ticks, text, row.enabled(draft));
    }
    const auto check = [&](int id, bool selected) {
        const auto value = selected ? BST_CHECKED : BST_UNCHECKED;
        if (IsDlgButtonChecked(window, id) != UINT(value)) CheckDlgButton(window, id, value);
    };
    enable(MaterialPage, live && !saving);
    check(MaterialPage, !dockPage);
    if (hasDock) {
        enable(DockPage, !saving);
        check(DockPage, dockPage);
        setText(window, AlignLeft, draftStyle.edge >= 2 ? L"靠上" : L"靠左");
        setText(window, AlignRight, draftStyle.edge >= 2 ? L"靠下" : L"靠右");
        for (int i = 0; i < 4; ++i) {
            enable(EdgeBottom + i, !saving);
            check(EdgeBottom + i, draftStyle.edge == uint32_t(i));
        }
        for (int i = 0; i < sliderCount; ++i) {
            const auto value = draftStyle.*sliders[i].field;
            const auto text = std::to_wstring(value) + (IconSize + i == Intensity ? L"%" : L" DIP");
            slider(IconSize + i, count + i, int(value), text.c_str(), true);
        }
        for (int i = 0; i < 3; ++i) {
            enable(AlignCenter + i, !saving);
            enable(ThemeLight + i, !saving);
            enable(Always + i, !saving);
            enable(Cycle + i, !saving);
            check(Cycle + i, draftStyle.window_behavior == uint32_t(i));
            check(AlignCenter + i, draftStyle.alignment == uint32_t(i));
            check(ThemeLight + i, draftStyle.theme == uint32_t(i));
            check(Always + i, draftStyle.visibility == uint32_t(i));
        }
    }
    check(Compare, comparing);
    for (int id : {Compare, Reset, Cancel, Apply}) enable(id, !saving);
    enable(Undo, !saving && dirty());
    setText(window, Cancel, confirming ? L"放弃更改" : L"取消");
    const auto status = saving ? L"正在应用并保存…" :
        confirming ? L"放弃未应用的更改？再次关闭可放弃，继续调整可保留。" :
        comparing ? L"正在显示原效果，再次切换可继续预览。" :
        dockPage ? L"主题、布局和动画可实时预览，自动隐藏在应用后生效。" :
        draft.preset == VG_FROST ? L"磨砂关闭折射与色散。双击参数名可还原单项。" :
        draft.blur >= .25f ? L"模糊达到 25% 时色散暂停。调低模糊可恢复原色散值。" :
        draft.refraction <= 0 ? L"折射为零时色散暂停。调高折射可恢复原色散值。" :
        draft.blur > 0 ? L"模糊越高，色散越弱。达到 25% 时暂停色散。" :
                                   L"双击参数名或按 Delete 还原单项，Ctrl+Z 撤销编辑。";
    setText(window, Feedback, status);
}

void MaterialEditor::preview(bool compare)
{
    confirming = false;
    comparing = compare;
    refresh();
    SendMessageW(panel, changed, VG_EDIT_PREVIEW, 0);
}

void MaterialEditor::editSlider(int id, bool reset)
{
    if (saving || !trackId(id) || !IsWindowEnabled(GetDlgItem(window, id))) return;
    const auto pos = int(SendDlgItemMessageW(window, id, TBM_GETPOS, 0, 0));
    if (id >= IconSize) {
        if (!hasDock || !dockPage) return;
        const auto& s = sliders[id - IconSize];
        const auto value = reset ? dockDefaults.*s.field : uint32_t(pos);
        if (draftStyle.*s.field == value) return;
        draftStyle.*s.field = value;
    } else {
        if (!live || dockPage) return;
        const auto& row = rows[id - Transparency];
        if (!row.enabled(draft)) return;
        if (reset) draft.*row.field = preset.*row.field;
        else if (pos != row.ticks(draft)) draft = row.edited(draft, pos);
        else return;
    }
    preview();
}

void MaterialEditor::command(int id)
{
    if (saving) return;
    if (hasDock && dockPage && ((id >= AlignCenter && id <= AlignRight) || (id >= Always && id <= Avoid) ||
                               (id >= ThemeLight && id <= ThemeSystem) || (id >= EdgeBottom && id <= EdgeRight) ||
                               (id >= Cycle && id <= Thumbnails))) {
        if (id >= Cycle) draftStyle.window_behavior = uint32_t(id - Cycle);
        else if (id >= EdgeBottom) draftStyle.edge = uint32_t(id - EdgeBottom);
        else if (id >= ThemeLight) draftStyle.theme = uint32_t(id - ThemeLight);
        else if (id >= Always) draftStyle.visibility = uint32_t(id - Always);
        else draftStyle.alignment = uint32_t(id - AlignCenter);
        preview();
        return;
    }
    switch (id) {
    case MaterialPage: case DockPage:
        visit(id == DockPage);
        break;
    case Compare:
        preview(IsDlgButtonChecked(window, Compare) == BST_CHECKED);
        break;
    case Reset:
        if (dockPage) {
            resetFields(draftStyle, &VgDockStyle::icon_dip, &VgDockStyle::alignment, &VgDockStyle::spacing,
                        &VgDockStyle::margin, &VgDockStyle::intensity, &VgDockStyle::visibility, &VgDockStyle::theme,
                        &VgDockStyle::edge, &VgDockStyle::window_behavior);
        } else {
            for (const auto& row : rows) draft.*row.field = preset.*row.field;
            draft = effectiveProfile(draft);
        }
        preview();
        break;
    case Undo:
        draft = original;
        draftStyle = savedStyle;
        if (GetFocus() == GetDlgItem(window, Undo)) SetFocus(GetDlgItem(window, dockPage ? IconSize : Transparency));
        preview();
        break;
    case Apply:
        saving = true;
        comparing = confirming = false;
        refresh();
        SendMessageW(panel, changed, VG_EDIT_APPLY, 0);
        break;
    case Cancel:
        draft = original;
        draftStyle = savedStyle;
        SendMessageW(panel, changed, VG_EDIT_CANCEL, 0);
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
    draftStyle = savedStyle;
    refresh();
    setText(window, Feedback, L"应用失败，已恢复原设置。请检查配置后重试。");
    SetFocus(GetDlgItem(window, dockPage ? IconSize : Transparency));
}

bool MaterialEditor::route(MSG& msg)
{
    if (!window || (msg.hwnd != window && !IsChild(window, msg.hwnd))) return false;
    if (msg.message == WM_KEYDOWN) {
        if ((msg.wParam == '3' && live) || msg.wParam == VK_F4) {
            SendMessageW(panel, WM_KEYDOWN, msg.wParam, msg.lParam);
            return true;
        }
        if (msg.wParam == VK_ESCAPE || (msg.wParam == 'Z' && GetKeyState(VK_CONTROL) < 0)) {
            command(msg.wParam == VK_ESCAPE ? Cancel : Undo);
            return true;
        }
        if (msg.wParam == VK_TAB && GetKeyState(VK_CONTROL) < 0 && hasDock && live && !saving) {
            visit(!dockPage);
            SetFocus(GetDlgItem(window, dockPage ? DockPage : MaterialPage));
            return true;
        }
        if (msg.wParam == VK_RETURN) {
            const int id = GetDlgCtrlID(msg.hwnd);
            if (trackId(id) || msg.hwnd == window) command(Apply);
            else SendMessageW(msg.hwnd, BM_CLICK, 0, 0);
            return true;
        }
    }
    return IsDialogMessageW(window, &msg) != FALSE;
}

LRESULT CALLBACK MaterialEditor::controlProc(HWND control, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR ref)
{
    auto self = reinterpret_cast<MaterialEditor*>(ref);
    const int id = GetDlgCtrlID(control);
    if (trackId(id) && (msg == WM_LBUTTONDBLCLK || (msg == WM_KEYDOWN && w == VK_DELETE))) {
        self->editSlider(id, true);
        return 0;
    }
    if (!self->background) return DefSubclassProc(control, msg, w, l);
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        const auto dc = BeginPaint(control, &ps);
        self->paintControl(control, dc);
        EndPaint(control, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return TRUE;
    case WM_MOUSEMOVE:
        if (self->hovered != control) {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, control, 0};
            TrackMouseEvent(&track);
            self->hovered = control;
            InvalidateRect(control, nullptr, FALSE);
        }
        break;
    case WM_MOUSELEAVE:
        if (self->hovered == control) self->hovered = nullptr;
        InvalidateRect(control, nullptr, FALSE);
        break;
    case WM_SETFOCUS: case WM_KILLFOCUS: case WM_ENABLE: case WM_UPDATEUISTATE:
    case WM_SETTEXT: case BM_SETCHECK: case BM_SETSTATE: case TBM_SETPOS: {
        const auto result = DefSubclassProc(control, msg, w, l);
        if (IsWindow(control)) InvalidateRect(control, nullptr, FALSE);
        return result;
    }
    }
    return DefSubclassProc(control, msg, w, l);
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
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        const auto dc = BeginPaint(hwnd, &ps);
        self->paint(dc, false);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_PRINTCLIENT:
        if (w) self->paint(reinterpret_cast<HDC>(w), (l & PRF_CHILDREN) != 0);
        return 0;
    case WM_ERASEBKGND: return TRUE;
    case WM_SETTINGCHANGE: case WM_SYSCOLORCHANGE:
        self->refreshTheme();
        break;
    case WM_DPICHANGED:
        self->layout(HIWORD(w), reinterpret_cast<RECT*>(l));
        return 0;
    case WM_HSCROLL: {
        const auto track = reinterpret_cast<HWND>(l);
        const int id = GetDlgCtrlID(track);
        if (track && track == GetDlgItem(hwnd, id)) self->editSlider(id, false);
        return 0;
    }
    case WM_COMMAND: {
        const int id = LOWORD(w);
        if (HIWORD(w) == STN_DBLCLK && id >= Label && id < Reading + count + sliderCount) {
            const int i = id - (id >= Reading ? Reading : Label);
            self->editSlider(i < count ? Transparency + i : IconSize + i - count, true);
        } else if (HIWORD(w) == BN_CLICKED) self->command(id);
        return 0;
    }
    case WM_KEYDOWN:
        if (w == VK_ESCAPE || w == VK_RETURN) self->command(w == VK_ESCAPE ? Cancel : Apply);
        return 0;
    case WM_CLOSE:
        if (!self->saving && self->dirty() && !self->confirming) {
            self->confirming = true;
            self->refresh();
            SetFocus(GetDlgItem(hwnd, Cancel));
        } else self->command(Cancel);
        return 0;
    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        self->window = self->hovered = nullptr;
        self->releaseCanvas();
        for (auto f : {self->body, self->heading, self->title, self->captionFont}) if (f) DeleteObject(f);
        self->body = self->heading = self->title = self->captionFont = nullptr;
        if (self->graphics) GdiplusShutdown(self->graphics);
        self->graphics = 0;
        break;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}
} // namespace vitra
