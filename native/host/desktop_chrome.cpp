#include "desktop_chrome.h"

#include <algorithm>
#include <cmath>

namespace vitra {

void paintDesktopSolid(HDC dc, int width, int height, float scale, int radius,
                       const wchar_t* status, bool available)
{
    const int saved = SaveDC(dc);
    if (!saved) return;
    const auto px = [scale](double dip) { return int(std::lround(dip * scale)); };
    const int middle = width / 2;
    const bool compact = width < px(300) || height < px(180);
    const int edge = std::max(1, px(1.3));
    const auto body = RGB(25, 38, 71);
    const auto ink = RGB(241, 247, 255);
    const auto secondary = RGB(183, 201, 232);

    SelectObject(dc, GetStockObject(NULL_PEN));
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SetDCBrushColor(dc, body);
    const RECT panel{0, 0, width, height};
    FillRect(dc, &panel, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    SetDCBrushColor(dc, RGB(132, 154, 213));
    RoundRect(dc, 0, 0, width, height, 2 * radius, 2 * radius);
    SetDCBrushColor(dc, body);
    const int diameter = 2 * std::max(0, radius - edge);
    RoundRect(dc, edge, edge, width - edge, height - edge, diameter, diameter);

    // The grip, inactive indicator and close target stay put when glass takes over.
    SetDCBrushColor(dc, secondary);
    RoundRect(dc, middle - px(18), px(13), middle + px(18), px(16), px(3), px(3));
    const auto disk = [&](int x, int y, int r, COLORREF color) {
        SetDCBrushColor(dc, color);
        Ellipse(dc, x - r, y - r, x + r, y + r);
    };
    disk(px(30), px(28), px(7), RGB(46, 57, 100));
    disk(px(30), px(28), px(4), RGB(186, 173, 255));
    const int cx = width - px(29), cy = px(27);
    disk(cx, cy, px(13), RGB(47, 62, 99));

    const auto line = [&](int x, int y, int u, int v) {
        MoveToEx(dc, x, y, nullptr);
        LineTo(dc, u, v);
    };
    HPEN pen = CreatePen(PS_SOLID, px(1.65), ink);
    auto oldPen = SelectObject(dc, pen);
    const int d = px(4.5);
    line(cx - d, cy - d, cx + d, cy + d);
    line(cx - d, cy + d, cx + d, cy - d);
    const int right = width - px(18), bottom = height - px(18);
    for (int length : {px(6), px(12)})
        line(right - length, bottom, right, bottom - length);
    SelectObject(dc, oldPen);
    DeleteObject(pen);

    SetBkMode(dc, TRANSPARENT);
    const auto text = [&](int left, int centerY, int end, int size, int weight, COLORREF color,
                          const wchar_t* value, bool brand = false) {
        HFONT font = CreateFontW(-px(size), 0, 0, 0, weight, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
            DEFAULT_PITCH, brand ? L"Segoe UI" : L"Microsoft YaHei UI");
        auto previous = SelectObject(dc, font);
        SetTextColor(dc, color);
        RECT bounds{left, centerY - px(size), end, centerY + px(size)};
        DrawTextW(dc, value, -1, &bounds, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX |
                  DT_END_ELLIPSIS | (brand ? DT_LEFT : DT_CENTER));
        SelectObject(dc, previous);
        DeleteObject(font);
    };
    text(px(44), px(27), middle - px(12), 16, FW_SEMIBOLD, ink, L"Vitra", true);
    const int y = height / 2 - (available ? px(compact ? 8 : 12) : 0);
    text(px(15), y, width - px(15), compact ? 16 : 21, FW_SEMIBOLD, ink, status);
    if (available) {
        text(px(16), y + px(compact ? 24 : 34), width - px(16), compact ? 13 : 15,
             FW_MEDIUM, RGB(126, 232, 241), L"双击启用桌面采集");
    }
    text(px(34), height - px(compact ? 23 : 30), width - px(34), compact ? 12 : 13,
         FW_NORMAL, secondary, available ? L"1 清透  ·  2 磨砂  ·  Esc 退出" : L"Esc 退出");
    RestoreDC(dc, saved);
}

} // namespace vitra
