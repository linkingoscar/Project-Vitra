#pragma once

// Shared drawing primitives for the Dock glyphs and the settings surface.
#include <algorithm>
#include <windows.h>
#include <objidl.h>

// Some Windows SDK versions use unqualified min/max inside GDI+ headers.
using std::max;
using std::min;
#include <gdiplus.h>

namespace vitra::visuals {
using namespace Gdiplus;

// GDI uses COLORREF, while GDI+ brushes take ARGB. Keep the color
// definition shared between the menu, icon labels and settings surface.
namespace palette {
inline constexpr COLORREF text = RGB(25, 41, 75), accent = RGB(42, 74, 180);
inline constexpr COLORREF mist = RGB(238, 244, 255), selection = RGB(213, 227, 255);
inline constexpr COLORREF outline = RGB(174, 197, 237), destructive = RGB(164, 40, 58);
inline Color brush(COLORREF c, BYTE opacity = 255)
{
    return Color(opacity, GetRValue(c), GetGValue(c), GetBValue(c));
}
}

inline Color ink(unsigned rgb, unsigned opacity = 255)
{
    return Color((opacity << 24) | rgb);
}

inline void roundPath(GraphicsPath& path, RectF r, float radius)
{
    const float d = std::min({radius * 2, r.Width, r.Height});
    const float x = r.GetRight() - d, y = r.GetBottom() - d;
    path.AddArc(RectF(r.X, r.Y, d, d), 180, 90);
    path.AddArc(RectF(x, r.Y, d, d), 270, 90);
    path.AddArc(RectF(x, y, d, d), 0, 90);
    path.AddArc(RectF(r.X, y, d, d), 90, 90);
    path.CloseFigure();
}

inline void box(Graphics& g, RectF r, float radius, Color top, Color bottom)
{
    GraphicsPath shape;
    roundPath(shape, r, radius);
    LinearGradientBrush brush(PointF(r.X, r.Y - 1), PointF(r.X + r.Width * 0.23f, r.GetBottom() + 1), top, bottom);
    brush.SetWrapMode(WrapModeTileFlipXY);
    g.FillPath(&brush, &shape);
}

inline void edge(Graphics& g, RectF r, float radius, Color color, float weight)
{
    GraphicsPath shape;
    roundPath(shape, r, radius);
    Pen pen(color, weight);
    g.DrawPath(&pen, &shape);
}

inline void disc(Graphics& g, float x, float y, float radius, Color color)
{
    SolidBrush brush(color);
    g.FillEllipse(&brush, RectF(x - radius, y - radius, radius * 2, radius * 2));
}

inline void line(Graphics& g, float x, float y, float u, float v, float weight, Color color)
{
    Pen pen(color, weight);
    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    g.DrawLine(&pen, x, y, u, v);
}

} // namespace vitra::visuals
