#include "time_view.h"
#include "dock/visuals.h"
#include <cwchar>

namespace vitra::e15::g {
namespace {
bool usable(const Face& face)
{
    const auto& g = face.geometry;
    const auto p = g.panel, a = g.area;
    const long long width = static_cast<long long>(p.right) - p.left;
    const long long height = static_cast<long long>(p.bottom) - p.top;
    return face.confirmed && p.left >= a.left && p.top >= a.top && p.right <= a.right &&
           p.bottom <= a.bottom && width > 0 && width <= 16384 && height > 0 && height <= 16384 &&
           g.scale > 0 && g.scale <= 16 && std::isfinite(g.radiusDip);
}

// One partition for both drawing and dispatch. Every cell owns its left/top
// edges; remainder pixels stay in the last row/column at fractional scales.
struct Layout {
    int w, h;
    explicit Layout(const Face& f)
        : w(f.geometry.panel.right - f.geometry.panel.left),
          h(f.geometry.panel.bottom - f.geometry.panel.top) {}

    RECT rect(int l, int t, int r, int b) const { return {w*l/100, h*t/100, w*r/100, h*b/100}; }
    RECT cell(int i) const
    {
        const auto body = rect(5, 23, 95, 83);
        const int x = i % 7, y = i / 7;
        const auto col = [&](int n) { return body.left + n*(body.right - body.left)/7; };
        const auto row = [&](int n) { return body.top + n*(body.bottom - body.top)/6; };
        return {col(x), row(y), col(x + 1), row(y + 1)};
    }
    RECT button(Part part) const
    {
        switch (part) {
        case Part::Open: return {0, 0, w, h};
        case Part::Hours: return rect(16, 73, 49, 93);
        case Part::Seconds: return rect(51, 73, 84, 93);
        case Part::Previous: return rect(5, 3, 17, 15);
        case Part::Next: return rect(70, 3, 82, 15);
        case Part::Close: return rect(83, 3, 95, 17);
        case Part::Today: return rect(8, 85, 41, 96);
        case Part::Pin: return rect(51, 85, 92, 96);
        default: return {};
        }
    }
};

constexpr Part controls[]{Part::Open, Part::Hours, Part::Seconds, Part::Previous,
                          Part::Next, Part::Today, Part::Pin, Part::Close};

bool enabled(Role role, Part part)
{
    if (role == Role::TopBar) return part == Part::Open;
    if (part == Part::Close) return true;
    if (role == Role::Clock) return part == Part::Hours || part == Part::Seconds;
    return part == Part::Previous || part == Part::Next || part == Part::Today ||
           (part == Part::Pin && role == Role::Popup);
}

// Match the existing input region, including transparent corners. Cut only
// the four corner blocks after rasterizing whole text and focus primitives.
void maskCorners(std::span<std::uint32_t> pixels, const Geometry& geo, int w, int h)
{
    const auto profile = atrium::CornerFor(float(w), float(h), float(geo.radius()));
    const int reach = int(std::ceil(profile.reach));
    for (int y = 0; y < reach; ++y) {
        for (int x = 0; x < reach; ++x) {
            if (atrium::CornerCoverage(x + .5f, y + .5f, float(w), float(h), profile) >= .5f) break;
            for (int row : {y, h - y - 1}) {
                pixels[row*w + x] = 0;
                pixels[row*w + w - x - 1] = 0;
            }
        }
    }
}
} // namespace

bool Face::fits(Role role) const
{
    if (!usable(*this)) return false;
    const Layout l(*this);
    const auto s = std::max(1.f, geometry.scale);
    if (role == Role::TopBar) return l.w >= 56*s && l.h >= 20*s;
    // R's minimum edit size. Larger default faces are 312x192 and 320x280.
    return l.w >= std::floor(96*s) && l.h >= std::floor(64*s);
}

bool Face::contains(POINT local) const
{
    if (!usable(*this)) return false;
    const auto p = geometry.panel;
    if (local.x < 0 || local.y < 0 || local.x >= p.right - p.left || local.y >= p.bottom - p.top) return false;
    return geometry.hit({p.left + local.x, p.top + local.y}) != HTTRANSPARENT;
}

Hit TimeView::hit(const Face& face, POINT local) const
{
    if (!visible || !face.fits(role) || !face.contains(local)) return {};
    const Layout l(face);
    for (auto part : controls) {
        const auto r = l.button(part);
        if (enabled(role, part) && PtInRect(&r, local)) return {part};
    }
    if (calendar()) {
        const auto cells = grid();
        for (int i = 0; i < 42; ++i) {
            const auto r = l.cell(i);
            if (cells[i].ok() && PtInRect(&r, local)) return {Part::Day, cells[i]};
        }
    }
    return {};
}

bool TimeView::paint(std::span<std::uint32_t> layer, const Face& face, bool focused,
                     const theme::Colors& c, bool overGlass) const
{
    using namespace Gdiplus;
    using visuals::brush;
    if (!visible || !face.fits(role)) {
        std::fill(layer.begin(), layer.end(), 0);
        return false;
    }
    const Layout l(face);
    if (layer.size() != size_t(l.w)*l.h) {
        std::fill(layer.begin(), layer.end(), 0);
        return false;
    }
    const auto selected = selection(), now = today();
    const auto focusItem = focus();
    const float scale = face.geometry.scale;
    const float unit = calendar() ? std::min(l.w/320.f, l.h/280.f) : std::min(l.w/312.f, l.h/192.f);
    const auto bounds = [](RECT r) {
        return RectF(float(r.left), float(r.top), float(r.right - r.left), float(r.bottom - r.top));
    };
    {
        Bitmap image(l.w, l.h, l.w * 4, PixelFormat32bppPARGB, reinterpret_cast<BYTE*>(layer.data()));
        Graphics graph(&image);
        if (image.GetLastStatus() != Ok || graph.GetLastStatus() != Ok) return false;
        graph.SetPageUnit(UnitPixel);
        graph.SetSmoothingMode(SmoothingModeAntiAlias);
        graph.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        graph.Clear(overGlass && !c.contrast ? Color(0, 0, 0, 0) : brush(c.panel));
        if (!overGlass && !c.contrast && role != Role::TopBar) {
            const RectF surface(1.f, 1.f, float(l.w - 2), float(l.h - 2));
            const float radius = float(face.geometry.radius());
            visuals::box(graph, surface, radius, brush(theme::mix(c.panel, c.card, 140)),
                         brush(theme::mix(c.panel, c.accent, 10)));
            visuals::edge(graph, surface, radius, brush(c.outline, 172), std::max(1.f, scale));
        }
        FontFamily ui(L"Microsoft YaHei UI");
        const auto family = ui.GetLastStatus() == Ok ? &ui : FontFamily::GenericSansSerif();
        StringFormat format;
        format.SetAlignment(StringAlignmentCenter);
        format.SetLineAlignment(StringAlignmentCenter);
        format.SetFormatFlags(StringFormatFlagsNoWrap);
        const auto text = [&](RECT r, const std::wstring& label, float size, COLORREF ink, bool bold = false) {
            const Font font(family, size, bold ? FontStyleBold : FontStyleRegular, UnitPixel);
            const SolidBrush fill(brush(ink));
            graph.DrawString(label.c_str(), -1, &font, bounds(r), &format, &fill);
        };
        const auto line = [&](RECT r, COLORREF color) {
            auto box = bounds(r);
            box.Inflate(-1.5f*scale, -1.5f*scale);
            visuals::edge(graph, box, box.Height*.25f, brush(color), std::max(1.f, 1.5f*scale));
        };

        if (calendar() && selected.ok()) {
            wchar_t title[32]{};
            swprintf_s(title, L"%d 年 %u 月", int(selected.year()), unsigned(selected.month()));
            text(l.rect(17, 3, 70, 15), title, 18*unit, c.text, true);
            constexpr PCWSTR days[]{L"日", L"一", L"二", L"三", L"四", L"五", L"六"};
            const auto week = l.rect(5, 15, 95, 23);
            for (int i = 0; i < 7; ++i) {
                const auto r = l.cell(i);
                text({r.left, week.top, r.right, week.bottom}, days[(i + prefs.firstWeekday) % 7], 12*unit, c.secondary);
            }
            const auto cells = grid();
            for (int i = 0; i < 42; ++i) {
                const auto d = cells[i];
                if (!d.ok()) continue;
                const auto r = l.cell(i);
                const bool chosen = d == selected;
                if (chosen) {
                    auto mark = bounds(r);
                    mark.Inflate(-3*unit, -3*unit);
                    const auto accent = c.contrast ? c.selection : c.accent;
                    visuals::box(graph, mark, 7*unit, brush(accent), brush(accent));
                }
                const auto onMark = c.contrast ? GetSysColor(COLOR_HIGHLIGHTTEXT) : c.panel;
                text(r, std::to_wstring(unsigned(d.day())), 14*unit,
                     chosen ? onMark : d.month() == selected.month() ? c.text : c.secondary, chosen || d == now);
                if (d == now) {
                    const float x = (r.left + r.right)*.5f, y = r.bottom - 5*unit;
                    visuals::line(graph, x - 3*unit, y, x + 3*unit, y, 1.5f*unit,
                                  brush(chosen ? onMark : c.accent));
                }
                if (focused && focusItem.part == Part::Day && chosen) line(r, c.text);
            }
        } else if (calendar()) {
            text(l.rect(5, 25, 95, 75), L"日期不可用", 16*unit, c.text);
        } else if (role == Role::Clock) {
            const auto label = digits();
            const float size = std::min(56.f, 430.f/float(label.size()))*unit;
            text(l.rect(4, 14, 96, 55), label, size, c.text, true);
            text(l.rect(5, 53, 95, 70), dateLabel(), 16*unit, c.secondary);
        }
        for (auto part : controls) {
            if (!enabled(role, part)) continue;
            auto r = l.button(part);
            std::wstring label;
            float size = 14*unit;
            switch (part) {
            case Part::Open:
                label = digits();
                size = std::min(14*scale, l.w/(.9f*float(label.size())));
                break;
            case Part::Hours: label = prefs.twelveHour ? L"12 小时" : L"24 小时"; break;
            case Part::Seconds: label = name({part}); break;
            case Part::Previous: label = L"‹"; size = 22*unit; break;
            case Part::Next: label = L"›"; size = 22*unit; break;
            case Part::Close: label = L"×"; size = 18*unit; break;
            case Part::Today: label = L"今天"; break;
            case Part::Pin: label = L"固定到桌面"; break;
            default: break;
            }
            if (part == Part::Hours || part == Part::Seconds || part == Part::Today || part == Part::Pin) {
                visuals::box(graph, bounds(r), 8*unit, brush(c.card), brush(c.card));
            }
            text(r, label, size, part == Part::Open ? c.text : c.accent, true);
            if (focused && focusItem.part == part) line(r, c.text);
        }
        if (graph.GetLastStatus() != Ok) return false;
    }
    maskCorners(layer, face.geometry, l.w, l.h);
    return true;
}
} // namespace vitra::e15::g
