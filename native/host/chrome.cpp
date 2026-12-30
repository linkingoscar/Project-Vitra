#include "chrome.h"

#include <algorithm>
#include <cmath>

namespace vitra {
namespace {

int px(float dip, float scale) { return static_cast<int>(std::lround(dip * scale)); }
int margin(int w, float scale) { return px(w < px(760, scale) ? 20.0f : 32.0f, scale); }

// Every selected font, brush and pen must be restored before deletion, even
// when these helpers are painting into someone else's memory DC.
class Selected {
    HDC dc;
    HGDIOBJ object, previous;

public:
    Selected(HDC target, HGDIOBJ item) : dc(target), object(item), previous(SelectObject(dc, object)) {}
    Selected(const Selected&) = delete;
    Selected& operator=(const Selected&) = delete;
    ~Selected()
    {
        if (previous && previous != HGDI_ERROR)
            SelectObject(dc, previous);
        DeleteObject(object);
    }
};

HFONT font(int height, int weight, bool chinese)
{
    return CreateFontW(-height, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS,
                       CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH,
                       chinese ? L"Microsoft YaHei UI" : L"Segoe UI");
}

bool chineseText()
{
    // Server images may not include the Windows supplemental Chinese fonts.
    static const bool available = [] {
        const HDC dc = CreateCompatibleDC(nullptr);
        if (!dc)
            return false;
        bool ok = false;
        {
            Selected face(dc, font(16, FW_NORMAL, true));
            WORD ids[2]{};
            ok = GetGlyphIndicesW(dc, L"清透", 2, ids, GGI_MARK_NONEXISTING_GLYPHS) == 2 &&
                 ids[0] != 0xffff && ids[1] != 0xffff;
        }
        DeleteDC(dc);
        return ok;
    }();
    return available;
}

int label(HDC dc, RECT r, const wchar_t* text, int height, int weight, COLORREF ink,
          UINT alignment = DT_LEFT, bool chinese = false)
{
    Selected face(dc, font(height, weight, chinese));
    const int mode = SetBkMode(dc, TRANSPARENT);
    const COLORREF color = SetTextColor(dc, ink);
    SIZE size{};
    const int count = lstrlenW(text);
    GetTextExtentPoint32W(dc, text, count, &size);
    DrawTextW(dc, text, count, &r, alignment | DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    SetTextColor(dc, color);
    SetBkMode(dc, mode);
    return size.cx;
}

void rounded(HDC dc, RECT r, int diameter, COLORREF fill, COLORREF outline, int stroke = 1)
{
    Selected brush(dc, CreateSolidBrush(fill));
    Selected pen(dc, CreatePen(PS_SOLID, stroke, outline));
    RoundRect(dc, r.left, r.top, r.right, r.bottom, diameter, diameter);
}

void mark(HDC dc, int x, int y, float scale)
{
    const auto p = [=](int u, int v) -> POINT {
        return {x + px(static_cast<float>(u), scale), y + px(static_cast<float>(v), scale)};
    };
    const auto facet = [&](POINT a, POINT b, POINT c, COLORREF color) {
        Selected brush(dc, CreateSolidBrush(color));
        Selected pen(dc, CreatePen(PS_SOLID, 1, color));
        const POINT triangle[]{a, b, c};
        Polygon(dc, triangle, 3);
    };
    facet(p(0, 4), p(10, 4), p(16, 32), RGB(144, 241, 255));
    facet(p(10, 4), p(21, 20), p(16, 32), RGB(73, 153, 248));
    facet(p(12, 23), p(24, 1), p(34, 1), RGB(184, 177, 255));
    facet(p(12, 23), p(34, 1), p(16, 32), RGB(132, 119, 254));
}

} // namespace

const wchar_t* buttonName(int index)
{
    static constexpr const wchar_t* zh[]{L"清透", L"磨砂", L"纯色", L"复位"};
    static constexpr const wchar_t* en[]{L"Clear", L"Frost", L"Solid", L"Reset"};
    return index >= 0 && index < buttonCount ? (chineseText() ? zh[index] : en[index]) : L"";
}

RECT buttonRect(int index, int w, int h, float scale)
{
    const int right = w - margin(w, scale) - (buttonCount - index - 1) * px(76, scale)
                      - (index == 3 ? 0 : px(8, scale));
    const int top = h - px(65, scale);
    return {right - px(70, scale), top, right, top + px(38, scale)};
}

void paintChrome(HDC dc, int w, int h, float scale, bool fallback)
{
    const bool zh = chineseText();
    const int pad = margin(w, scale);
    mark(dc, pad, px(20, scale), scale);
    RECT title{pad + px(45, scale), 0, w / 2, px(74, scale)};
    title.left += label(dc, title, L"Vitra", px(23, scale), FW_SEMIBOLD, RGB(246, 249, 255));
    title.left += px(12, scale);
    label(dc, title, L"/   Glass Demo", px(16, scale), FW_NORMAL, RGB(193, 210, 245));

    const auto status = fallback ? (zh ? L"纯色回退" : L"Solid fallback")
                                 : (zh ? L"合成网格" : L"Synthetic grid");
    const int span = label(dc, {w / 2, 0, w - pad, px(74, scale)}, status, px(14, scale), FW_MEDIUM,
                           RGB(215, 227, 255), DT_RIGHT, zh);
    const int cx = w - pad - span - px(13, scale), cy = px(37, scale), radius = px(4, scale);
    const auto tint = fallback ? RGB(255, 199, 111) : RGB(117, 238, 226);
    rounded(dc, {cx - radius, cy - radius, cx + radius, cy + radius}, 2 * radius, tint, tint);

    const RECT actions = buttonRect(0, w, h, scale);
    const auto hint = zh ? L"拖动移动  ·  滚轮或拖边缩放" : L"Drag to move  ·  Wheel or edges to resize";
    label(dc, {pad, actions.top, actions.left - px(12, scale), actions.bottom}, hint,
          px(w < px(760, scale) ? 13.0f : 15.0f, scale), FW_NORMAL, RGB(200, 215, 245), DT_LEFT, zh);
}

void paintButton(HDC dc, RECT bounds, int index, int selected, float scale, bool pressed, bool focused)
{
    const bool active = index == selected && index != 3;
    const auto base = RGB(18, 27, 53);
    const auto fill = active ? (pressed ? RGB(131, 201, 237) : RGB(183, 231, 255))
                             : (pressed ? RGB(57, 79, 121) : base);
    const auto edge = active ? RGB(215, 246, 255) : RGB(73, 92, 132);
    const auto ink = active ? RGB(12, 34, 61) : RGB(222, 235, 255);
    const HBRUSH background = CreateSolidBrush(base);
    FillRect(dc, &bounds, background);
    DeleteObject(background);
    const int inset = px(1, scale);
    InflateRect(&bounds, -inset, -inset);
    rounded(dc, bounds, px(22, scale), fill, edge);
    if (focused) {
        const int gap = px(3, scale);
        InflateRect(&bounds, -gap, -gap);
        rounded(dc, bounds, px(16, scale), fill, active ? RGB(13, 78, 145) : RGB(142, 217, 255), px(2, scale));
    }
    if (pressed)
        OffsetRect(&bounds, 0, px(1, scale));
    label(dc, bounds, buttonName(index), px(14, scale), FW_SEMIBOLD, ink, DT_CENTER, chineseText());
}

void paintSolid(HDC dc, RECT panel, int radius, float scale)
{
    rounded(dc, panel, 2 * radius, RGB(25, 38, 71), RGB(132, 165, 218), px(2, scale));
    label(dc, panel, L"Vitra", px(26, scale), FW_SEMIBOLD, RGB(222, 237, 255), DT_CENTER);
    Selected pen(dc, CreatePen(PS_SOLID, px(1.5f, scale), RGB(149, 183, 233)));
    const int inset = std::max(px(14, scale), radius / 2);
    const int x = panel.right - inset, y = panel.bottom - inset;
    for (int i = 1; i <= 3; ++i) {
        const int length = i * px(5, scale);
        MoveToEx(dc, x - length, y, nullptr);
        LineTo(dc, x, y - length);
    }
}

} // namespace vitra
