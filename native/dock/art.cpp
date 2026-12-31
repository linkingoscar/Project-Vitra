#include "art.h"
#include "layout.h"

#include <algorithm>
#include <cmath>
#include <objidl.h>

// Some Windows SDK versions use unqualified min/max inside GDI+ headers.
using std::max;
using std::min;
#include <gdiplus.h>

namespace vitra::dock {
namespace {
using namespace Gdiplus;

Color ink(unsigned rgb, unsigned opacity = 255)
{
    return Color((opacity << 24) | rgb);
}

void roundPath(GraphicsPath& path, RectF r, float radius)
{
    const float d = std::min({radius * 2, r.Width, r.Height});
    const float x = r.GetRight() - d, y = r.GetBottom() - d;
    path.AddArc(RectF(r.X, r.Y, d, d), 180, 90);
    path.AddArc(RectF(x, r.Y, d, d), 270, 90);
    path.AddArc(RectF(x, y, d, d), 0, 90);
    path.AddArc(RectF(r.X, y, d, d), 90, 90);
    path.CloseFigure();
}

void box(Graphics& g, RectF r, float radius, Color top, Color bottom)
{
    GraphicsPath shape;
    roundPath(shape, r, radius);
    LinearGradientBrush brush(PointF(r.X, r.Y - 1), PointF(r.X + r.Width * 0.23f, r.GetBottom() + 1), top, bottom);
    brush.SetWrapMode(WrapModeTileFlipXY);
    g.FillPath(&brush, &shape);
}

void edge(Graphics& g, RectF r, float radius, Color color, float weight)
{
    GraphicsPath shape;
    roundPath(shape, r, radius);
    Pen pen(color, weight);
    g.DrawPath(&pen, &shape);
}

void disc(Graphics& g, float x, float y, float radius, Color color)
{
    SolidBrush brush(color);
    g.FillEllipse(&brush, RectF(x - radius, y - radius, radius * 2, radius * 2));
}

void line(Graphics& g, float x, float y, float u, float v, float weight, Color color)
{
    Pen pen(color, weight);
    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    g.DrawLine(&pen, x, y, u, v);
}

// Each built-in pictogram has its own silhouette on a 48-unit design grid.
void folder(Graphics& g)
{
    box(g, {1, 6, 22, 13}, 4, ink(0xffe79d), ink(0xf5980d));
    box(g, {1, 10, 46, 32}, 5, ink(0xffb32c), ink(0xba5704));
    box(g, {5, 14, 38, 18}, 2, ink(0xfffdf5), ink(0xffe5ae));
    box(g, {1, 18, 46, 25}, 5, ink(0xffdf71), ink(0xff9b12));
    line(g, 6, 18.6f, 42, 18.6f, 1.2f, ink(0xfff6c4));
    line(g, 30, 35, 39, 35, 2.5f, ink(0xfff9dc, 205));
}

void browser(Graphics& g)
{
    box(g, {1, 1, 46, 46}, 23, ink(0x40d6ff), ink(0x1252d4));
    GraphicsPath curl;
    curl.AddBezier(2.f, 30.f, 5.f, 9.f, 34.f, 6.f, 42.f, 24.f);
    curl.AddBezier(42.f, 24.f, 37.f, 19.f, 18.f, 17.f, 17.f, 30.f);
    curl.AddBezier(17.f, 30.f, 17.f, 40.f, 33.f, 43.f, 43.f, 34.f);
    curl.AddBezier(43.f, 34.f, 33.f, 54.f, 8.f, 49.f, 2.f, 30.f);
    LinearGradientBrush ocean(PointF(5, 12), PointF(39, 41), ink(0x1266ce), ink(0x0a267d));
    g.FillPath(&ocean, &curl);
    GraphicsPath crest;
    crest.AddBezier(2.f, 18.f, 10.f, -12.f, 53.f, 2.f, 46.f, 29.f);
    crest.AddBezier(46.f, 29.f, 42.f, 40.f, 21.f, 39.f, 21.f, 26.f);
    crest.AddBezier(21.f, 26.f, 32.f, 30.f, 35.f, 21.f, 26.f, 16.f);
    crest.AddBezier(26.f, 16.f, 17.f, 11.f, 8.f, 13.f, 2.f, 18.f);
    LinearGradientBrush sea(PointF(8, 22), PointF(40, 6), ink(0x02c3de), ink(0x82ffc1));
    g.FillPath(&sea, &crest);
}

void notebook(Graphics& g)
{
    box(g, {4, 4, 39, 42}, 7, ink(0x4edaff), ink(0x116fce));
    box(g, {7, 8, 33, 33}, 4, ink(0xffffff), ink(0xc3eaff));
    for (float x : {13.f, 20.f, 27.f, 34.f}) {
        line(g, x, 4, x, 10, 3.4f, ink(0x115591));
        line(g, x, 3, x, 8, 1.6f, ink(0xcef6ff));
    }
    for (float y : {17.f, 23.f, 29.f}) line(g, 13, y, y == 29 ? 22.f : 32.f, y, 2, ink(0x699dca));
    const auto saved = g.Save();
    g.TranslateTransform(35, 31);
    g.RotateTransform(34);
    box(g, {-3.5f, -13, 7, 25}, 2, ink(0xffb840), ink(0xff782f));
    line(g, -1, -9, -1, 10, 1.5f, ink(0xffdf86));
    SolidBrush graphite(ink(0x243765));
    const Point tip[]{{-3, 11}, {3, 11}, {0, 17}};
    g.FillPolygon(&graphite, tip, 3);
    g.Restore(saved);
}

void calculator(Graphics& g)
{
    box(g, {5, 1, 38, 46}, 8, ink(0x596c90), ink(0x16223e));
    edge(g, {5, 1, 38, 46}, 8, ink(0xd8eaff, 170), 1);
    box(g, {10, 6, 28, 10}, 3, ink(0xc5e2ff), ink(0xf2faff));
    line(g, 30, 9, 30, 13, 1.5f, ink(0x254d7a));
    line(g, 34, 9, 34, 13, 1.5f, ink(0x254d7a));
    for (float y : {22.f, 30.f, 38.f}) {
        for (float x : {13.f, 21.f, 29.f}) disc(g, x, y, 2.5f, ink(0xe1edff));
    }
    disc(g, 36.5f, 22, 2.7f, ink(0xffc248));
    box(g, {33.5f, 27, 6, 14}, 3, ink(0xffc54a), ink(0xff781e));
}

void palette(Graphics& g)
{
    GraphicsPath form;
    form.AddBezier(3.f, 32.f, -8.f, 6.f, 30.f, -5.f, 42.f, 15.f);
    form.AddBezier(42.f, 15.f, 50.f, 31.f, 36.f, 34.f, 31.f, 30.f);
    form.AddBezier(31.f, 30.f, 21.f, 23.f, 24.f, 36.f, 25.f, 39.f);
    form.AddBezier(25.f, 39.f, 27.f, 49.f, 8.f, 46.f, 3.f, 32.f);
    LinearGradientBrush ivory(PointF(18, 4), PointF(23, 45), ink(0xfffef4), ink(0xffbc81));
    g.FillPath(&ivory, &form);
    disc(g, 12, 32, 4, ink(0xff4e52));
    disc(g, 10, 21, 4, ink(0xffb006));
    disc(g, 18, 12, 4, ink(0x00c58e));
    disc(g, 29, 13, 4, ink(0x3593ef));
    disc(g, 36, 22, 4, ink(0x9856ea));
    line(g, 29, 35, 45, 4, 4, ink(0x6e3db7));
    line(g, 28, 36, 31, 30, 5, ink(0xa7d4ff));
    disc(g, 26, 40, 4, ink(0x24366d));
    line(g, 25, 41, 21, 44, 2, ink(0x343d82));
}

void settings(Graphics& g)
{
    box(g, {2, 2, 44, 44}, 12, ink(0x9eb3cd), ink(0x344867));
    edge(g, {2, 2, 44, 44}, 12, ink(0xeaf8ff, 160), 1);
    const auto saved = g.Save();
    g.TranslateTransform(24, 24);
    for (int i = 0; i < 8; ++i) {
        line(g, 0, -10, 0, -15, 6, ink(0xe5f2ff));
        g.RotateTransform(45);
    }
    g.Restore(saved);
    disc(g, 24, 24, 14, ink(0xe5f2ff));
    disc(g, 24, 24, 8, ink(0x324762));
    disc(g, 24, 24, 5, ink(0x5fc5ff));
}

void console(Graphics& g)
{
    box(g, {1, 5, 46, 38}, 7, ink(0x43516a), ink(0x080d1e));
    edge(g, {1, 5, 46, 38}, 7, ink(0xcbdfff, 190), 1.2f);
    for (float x : {9.f, 14.f, 19.f}) disc(g, x, 11, 1.25f, ink(0xb5c6de));
    line(g, 10, 20, 17, 26, 3.2f, ink(0x5bf8df));
    line(g, 10, 32, 17, 26, 3.2f, ink(0x5bf8df));
    line(g, 23, 32, 34, 32, 3.2f, ink(0xf2faff));
}

void chart(Graphics& g)
{
    box(g, {2, 3, 44, 42}, 10, ink(0xf9faff), ink(0x9acdff));
    box(g, {6, 8, 36, 32}, 5, ink(0x118ae3), ink(0x21399e));
    for (float y : {16.f, 24.f, 32.f}) line(g, 7, y, 41, y, 0.7f, ink(0xe1f4ff, 100));
    const Point pts[]{{7, 31}, {14, 31}, {19, 18}, {24, 29}, {30, 13}, {34, 23}, {41, 23}};
    Pen stroke(ink(0x7affdc), 2.7f);
    stroke.SetLineJoin(LineJoinRound);
    g.DrawLines(&stroke, pts, ARRAYSIZE(pts));
}

void menu(Graphics& g, const Art& art)
{
    box(g, {1, 1, 46, 46}, 23, ink(0x324568, 247), ink(0x101b36, 250));
    edge(g, {1, 1, 46, 46}, 23, ink(0xe9ffff, 152), 1.3f);
    const Point left[]{{9, 14}, {17, 14}, {26, 30}, {24, 37}};
    const Point right[]{{30, 11}, {39, 11}, {25, 37}, {20, 32}};
    LinearGradientBrush azure(PointF(11, 13), PointF(25, 37), ink(0x91ffff), ink(0x3a88ee));
    LinearGradientBrush violet(PointF(32, 12), PointF(22, 37), ink(0xe4deff), ink(0x928aff));
    g.FillPolygon(&azure, left, 4);
    g.FillPolygon(&violet, right, 4);
    disc(g, 40, 39, 6, ink(0x112240));
    disc(g, 40, 39, 3.9f, ink(art.live ? 0x51ffce : 0xb6a0ff));
}

bool applicationIcon(Graphics& g, const atrium::IconImage& icon)
{
    if (icon.Empty()) return false;
    // GDI+ exposes only a mutable scan0 signature. This view is a drawing
    // source, never a render target, and the tile keeps its storage alive.
    Bitmap image(icon.width, icon.height, icon.width * 4, PixelFormat32bppPARGB,
                 const_cast<BYTE*>(icon.Data()));
    return image.GetLastStatus() == Ok && g.DrawImage(&image, RectF(0, 0, 48, 48)) == Ok;
}

void paintTile(Graphics& g, const Art& art, int index, RECT r, int height, float scale)
{
    const bool system = index == int(art.tiles.size());
    const Tile* tile = system ? nullptr : &art.tiles[index];
    const float x = float(r.left), y = float(r.top), size = float(r.right - r.left);
    const float cx = x + size * 0.5f;
    const auto saved = g.Save();
    g.TranslateTransform(x, y);
    g.ScaleTransform(size / 48, size / 48);
    const float radius = system ? 24.f : 13.f;
    if (art.focused == index) {
        edge(g, {-3, -3, 54, 54}, radius, ink(0x11264e, 185), 4.7f);
        edge(g, {-3, -3, 54, 54}, radius, ink(0xe1fcff), 2.2f);
    }
    // Tight, feathered underprint keeps the glyphs legible on light glass.
    for (int i = 0; i < 4; ++i) {
        const float d = float(i) * 1.3f;
        box(g, {4 - d, 8 - d, 40 + 2*d, 37 + 2*d}, radius + d,
            ink(0x0a1635, 6), ink(0x09132b, 38 - i*8));
    }
    if (system) menu(g, art);
    else switch (tile->app) {
        case 1: folder(g); break;
        case 2: browser(g); break;
        case 3: notebook(g); break;
        case 4: calculator(g); break;
        case 5: palette(g); break;
        case 6: settings(g); break;
        case 7: console(g); break;
        case 8: chart(g); break;
        default:
            if (!applicationIcon(g, tile->icon)) {
                box(g, {3, 3, 42, 42}, 11, ink(0xb4a7ff), ink(0x5446c0));
                for (float u : {16.f, 32.f})
                    for (float v : {16.f, 32.f}) disc(g, u, v, 5, ink(0xffffff, 233));
            }
    }
    g.Restore(saved);
    if (!tile || (!tile->count && !tile->active)) return;
    const float bottom = height - 9 * scale;
    if (tile->active) {
        line(g, cx - 6*scale, bottom, cx + 6*scale, bottom, 5.8f*scale, ink(0x081b3e, 159));
        line(g, cx - 6*scale, bottom, cx + 6*scale, bottom, 3.3f*scale, ink(0x78f6ff));
    } else {
        const bool multi = tile->count > 1;
        for (int i = 0; i < (multi ? 2 : 1); ++i) {
            const float dot = cx + (multi ? (i ? 3.6f : -3.6f)*scale : 0);
            disc(g, dot, bottom, 3*scale, ink(0x0a1b3e, 125));
            disc(g, dot, bottom, 1.9f*scale, ink(0xffffff, 244));
        }
    }
}

void bubble(Graphics& g, int width, int height, float scale, const Art& art)
{
    const bool notice = !art.message.empty();
    const int index = art.hovered >= 0 ? art.hovered : art.focused;
    if (!notice && (index < 0 || index > int(art.tiles.size()))) return;
    const auto* label = notice ? art.message.c_str() : index < int(art.tiles.size())
        ? art.tiles[index].label.c_str() : !art.live ? L"Vitra · 纯色" :
        art.frost ? L"Vitra · 磨砂" : L"Vitra · 清透";
    if (!*label) return;
    const RECT tile = tileRect(index, width, height, scale, art);
    const float anchor = notice ? width * 0.5f : (tile.left + tile.right) * 0.5f;
    FontFamily family(L"Microsoft YaHei UI");
    Font font(family.IsAvailable() ? &family : FontFamily::GenericSansSerif(),
              13.5f * scale, FontStyleRegular, UnitPixel);
    StringFormat format;
    format.SetFormatFlags(StringFormatFlagsNoWrap);
    format.SetTrimming(StringTrimmingEllipsisCharacter);
    format.SetAlignment(StringAlignmentCenter);
    format.SetLineAlignment(StringAlignmentCenter);
    RectF measured{};
    g.MeasureString(label, -1, &font, PointF(0, 0), &format, &measured);
    const float margin = 4 * scale;
    const float w = std::min({std::ceil(measured.Width + 22*scale), 320*scale, width - margin*2});
    if (w <= 0) return;
    const float x = std::clamp(anchor - w*0.5f, margin, std::max(margin, width - w - margin));
    const float y = height - (notice ? 132 : 135)*scale;
    const float h = 31 * scale;
    box(g, {x, y+2*scale, w, h}, 11*scale, ink(0x09142d, 50), ink(0x09142d, 73));
    const RectF bounds(x, y, w, h);
    box(g, bounds, 11*scale, ink(0x263652, 248), ink(0x0b162f, 249));
    edge(g, bounds, 11*scale, ink(0xcde7ff, 146), scale);
    const SolidBrush text(ink(0xffffff));
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    g.DrawString(label, -1, &font, RectF(x+6*scale, y, w-12*scale, h), &format, &text);
}
} // namespace

RECT tileRect(int index, int width, int height, float scale, const Art& art)
{
    const int count = int(art.tiles.size());
    if (index < 0 || index > count || !std::isfinite(scale) || scale <= 0) return {};
    double cx = layout::centerX(index, count, width, scale);
    double cy = height - layout::baseline * scale;
    double size = layout::iconSize;
    const auto row = art.row.tiles();
    if (index == count) {
        size = 36 + 8 * art.menuZoom.value;
        cy -= 6 * art.menuZoom.value * scale;
    } else if (row.size() == art.tiles.size()) {
        const auto& tile = row[index];
        size = tile.size;
        cx = (tile.left + size * .5) * scale;
        cy = height + (tile.top + size * .5 - layout::body) * scale;
    }
    // Keep the hit target and wave intact. The press follows the moving tile
    // in the reorder preview, then rebounds on its own slot after a click.
    const int button = art.pressed >= 0 ? art.pressed : art.released;
    if (index == button) size *= 1.f - .09f * art.pressDepth.value;
    const auto extent = std::max(1L, std::lround(size * scale));
    const auto left = std::lround(cx - extent*0.5f), top = std::lround(cy - extent*0.5f);
    return {left, top, left + extent, top + extent};
}

void Art::trackPixels(float dpi)
{
    const int count = int(tiles.size());
    motionChanged = true;
    if (tiles.size() > motion::HoverRow::capacity || !std::isfinite(dpi) || dpi <= 0) {
        previous.count = -1;
        return;
    }
    motionChanged = previous.count != count || previous.hovered != hovered ||
                    previous.focused != focused || previous.pressed != pressed;
    previous.count = count;
    previous.hovered = hovered;
    previous.focused = focused;
    previous.pressed = pressed;
    const int width = std::lround((layout::ends + layout::pitch * count) * dpi);
    const auto height = layout::overlayHeight(dpi);
    for (int i = 0; i <= count; ++i) {
        const auto next = tileRect(i, width, height, dpi, *this);
        auto& prior = previous.bounds[i];
        if (prior.left != next.left || prior.top != next.top || prior.right != next.right)
            motionChanged = true; // Extents are square.
        prior = next;
    }
}

void paintArt(void* pixels, int width, int height, float scale, const Art& art)
{
    using namespace Gdiplus;
    if (!pixels || width <= 0 || height <= 0 || scale <= 0) return;
    Bitmap target(width, height, width * 4, PixelFormat32bppPARGB, static_cast<BYTE*>(pixels));
    Graphics g(&target);
    g.SetPageUnit(UnitPixel);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    const float x = width - layout::dividerInset * scale, y = height - layout::baseline * scale;
    line(g, x, y-19*scale, x, y+19*scale, 2*scale, ink(0x0a1838, 89));
    line(g, x+scale, y-19*scale, x+scale, y+19*scale, scale, ink(0xffffff, 158));
    for (int i = 0; i <= int(art.tiles.size()); ++i)
        paintTile(g, art, i, tileRect(i, width, height, scale, art), height, scale);
    bubble(g, width, height, scale, art);
}

} // namespace vitra::dock
