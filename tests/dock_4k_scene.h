// Self-contained desktop fixture. Every window and pixel belongs to this
// test. No live desktop, system clipboard, files or user profile are read.
#pragma once
#include "backdrop.h"
#include "visuals.h"

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace synthetic4k {
using namespace vitra::visuals;
using Image = std::vector<std::uint32_t>;
constexpr int width = 3840, height = 2160, taskbar = 86;
constexpr float dpi = 2.f;
constexpr RECT document{544, 428, 1152, 1330};
constexpr RECT video{2450, 370, 3602, 1018};
constexpr RECT silk{1600, 1872, 2240, 2050};

inline void text(Graphics& g, float x, float y, const std::wstring& value, float size,
                 unsigned rgb, bool strong = false, bool mono = false)
{
    Font font(mono ? L"Consolas" : L"Segoe UI", size, strong ? FontStyleBold : FontStyleRegular, UnitPixel);
    SolidBrush fill(ink(rgb));
    g.DrawString(value.c_str(), -1, &font, PointF{x, y}, &fill);
}

inline void window(Graphics& g, RectF bounds, unsigned top, unsigned base, PCWSTR title, unsigned fg)
{
    for (float d : {36.f, 24.f, 16.f, 8.f, 3.f})
        box(g, {bounds.X - d, bounds.Y - d + 14, bounds.Width + 2*d, bounds.Height + 2*d},
            24 + d, ink(0x04071d, 17), ink(0x04071d, 36));
    box(g, bounds, 24, ink(top), ink(base));
    edge(g, bounds, 24, ink(0xffffff, 88), 2.f);
    const float x = bounds.X + 38, y = bounds.Y + 39, r = bounds.GetRight() - 48;
    text(g, x, y - 18, title, 26, fg, true);
    line(g, r-151, y, r-131, y, 2, ink(fg));
    edge(g, {r-81, y-9, 19, 18}, 2, ink(fg), 2);
    line(g, r-9, y-9, r+9, y+9, 2, ink(fg));
    line(g, r-9, y+9, r+9, y-9, 2, ink(fg));
    line(g, bounds.X, y+40, bounds.GetRight(), y+40, 2, ink(fg, 42));
}

inline void editor(Graphics& g)
{
    window(g, {242, 242, 1476, 1196}, 0x222b42, 0x111728, L"Studio      /      Aurora", 0xe5ecfa);
    const auto h = g.Save();
    line(g, 504, 321, 504, 1368, 2, ink(0x39435b));
    text(g, 274, 358, L"WORKSPACE", 20, 0x8c9cbe, true);
    box(g, {256, 497, 230, 56}, 10, ink(0x375178), ink(0x30486f));
    int f{};
    for (auto name : {L"assets", L"source", L"sky.cpp", L"sky.h", L"layers.h", L"shaders", L"README.md"}) {
        const bool folder = f < 2 || f == 5;
        const float y = 413 + f * 56.f;
        disc(g, folder ? 286.f : 312.f, y, 7, ink(folder ? 0xfdc97c : 0x74cfee));
        text(g, folder ? 304.f : 330.f, y-16, name, 22, 0xe1eafb);
        ++f;
    }
    text(g, 552, 354, L"sky.cpp", 23, 0xe4f2ff, true);
    text(g, 766, 354, L"layers.h", 23, 0x8294b6);
    line(g, 525, 409, 695, 409, 4, ink(0x5fbff8));
    constexpr PCWSTR rows[]{
        L"#include \"sky.h\"", L"", L"namespace sky {", L"  const int layers = 12;",
        L"  const float sun = .74f;", L"", L"  float haze(float h)", L"  {",
        L"    return exp(-h * h);", L"  }", L"", L"  void draw(Frame& view)",
        L"  {", L"    view.clear(night);", L"    for (auto& p : peaks) {",
        L"      auto v = haze(p.y);", L"      view.light(p, v);", L"    }",
        L"    view.mix(blue, sun);", L"    view.present();", L"  }", L"}"
    };
    g.SetClip(Rect(document.left, document.top, document.right-document.left, document.bottom-document.top));
    for (int i = 0; i < int(ARRAYSIZE(rows)); ++i) {
        const float y = 433 + 41.f * i;
        text(g, 552, y, std::to_wstring(i + 1), 24, 0x7789a8, false, true);
        const auto color = i % 5 == 0 ? 0x82e9c5 : i % 3 == 0 ? 0xe0a8ff : 0xcde1ff;
        text(g, 628, y, rows[i], 27, color, false, true);
    }
    g.Restore(h);
    line(g, 242, 1368, 1690, 1368, 2, ink(0x3c4561));
    disc(g, 292, 1402, 9, ink(0x73efbc));
    text(g, 318, 1386, L"main       0 errors      0 warnings                Ln 17, Col 4       UTF-8", 23, 0xb9cced);
}

// A wide, high-frequency landscape gives the synthetic player a moving
// textured image. Varying ridge frequencies prevent a repeating test grid.
inline void player(Graphics& g)
{
    window(g, {2418, 258, 1216, 1108}, 0x202439, 0x121425, L"Film room      /      Last light", 0xe1e5ff);
    const auto state = g.Save();
    g.TranslateTransform(float(video.left), float(video.top));
    g.SetClip(Rect(0, 0, 1152, 648));
    LinearGradientBrush sky(PointF(0, 0), PointF(0, 470), ink(0x713ca3), ink(0xffbe70));
    g.FillRectangle(&sky, 0, 0, 1152, 648);
    for (int i = 0; i < 300; ++i)
        disc(g, float((i * 59 + 19 * i*i) % 1152), float((i * 123 + 53 * i*i) % 258),
             .6f + .33f * (i%4), ink(0xffefd2, 72 + i % 110));
    for (int i = 10; i > 0; --i) disc(g, 766, 275, 112.f + 12*i, ink(0xffde87, 12));
    disc(g, 766, 275, 111, ink(0xffe7a4));
    constexpr unsigned ranges[]{0xd1728d, 0xad588a, 0x763e80, 0x482c68, 0x271e4f, 0x161635};
    for (int k = 0; k < int(ARRAYSIZE(ranges)); ++k) {
        PointF points[580]{{0, 680}};
        for (int j = 0; j <= 576; ++j) {
            const float x = j * 2.f, u = x + k * 269;
            points[j+1] = {x, 313 + k * 53.f + 56 * std::sin(u*.008f) + 28 * std::sin(u*.019f) +
                                 10 * std::cos(u*.065f) + 4 * std::sin(u*.21f) + 3 * std::sin(u*.72f)};
        }
        points[578] = {1152, 680};
        SolidBrush fill(ink(ranges[k]));
        g.FillPolygon(&fill, points, 579);
    }
    g.Restore(state);
    text(g, 2454, 1046, L"Last light", 36, 0xf8faff, true);
    text(g, 3220, 1059, L"UHD     /     00:02:18     /     04:36", 23, 0xb5bdde);
    for (int i = 0; i < 161; ++i) {
        const float x = 2458 + 7.f * i;
        const float a = 6.f + std::abs(31 * std::sin(i*.12f) + 15 * std::cos(i*1.2f));
        line(g, x, 1180-a, x, 1180+a, 4, ink(i <= 80 ? 0x76d9fc : 0x455471));
    }
    line(g, 2456, 1284, 3572, 1284, 6, ink(0x404664));
    line(g, 2456, 1284, 3014, 1284, 6, ink(0x57cafa));
    disc(g, 3014, 1284, 12, ink(0xebfbff));
}

inline void worksheet(Graphics& g)
{
    window(g, {1172, 618, 1200, 1046}, 0xf9fbff, 0xecf1fd, L"Notebook      /      Coast survey", 0x253a57);
    text(g, 1232, 743, L"Pacific swell", 56, 0x192e53, true);
    text(g, 1234, 830, L"Buoy 07      /      North shore      /      24 hour observations", 26, 0x59708b);
    box(g, {2064, 758, 242, 66}, 32, ink(0xe1eefc), ink(0xdce9fb));
    disc(g, 2104, 791, 9, ink(0x13967b));
    text(g, 2125, 775, L"Recording", 24, 0x195476, true);
    const auto plot = [](float x, float phase) {
        return 1172 - (x-1290)*.10f + 48*std::sin(x*.017f+phase) + 28*std::sin(x*.041f+phase)
            + 13*std::sin(x*.11f) + 45*std::cos(x*.006f + phase);
    };
    for (int i = 0; i <= 4; ++i) {
        const float y = 940 + 88.f * i;
        text(g, 1234, y-14, std::to_wstring(4-i), 24, 0x5b7393);
        line(g, 1290, y, 2300, y, 1.6f, ink(0xcdd7eb));
    }
    for (int i = 0; i <= 6; ++i) {
        const float x = 1290 + i * 168.f;
        line(g, x, 940, x, 1292, 1.6f, ink(0xd7deed));
        text(g, x-12, 1314, std::to_wstring(i*4), 24, 0x5b7393);
    }
    for (int series = 1; series >= 0; --series) {
        const auto color = ink(series ? 0x9c87f5 : 0x187acc);
        PointF path[253]{};
        for (int i = 0; i < 253; ++i) {
            const float x = 1290 + i*4.f;
            path[i] = {x, plot(x, series * 1.9f) + 55.f * series};
        }
        Pen pen(color, 5.f);
        g.DrawLines(&pen, path, ARRAYSIZE(path));
        for (int i = 0; i <= 252; i += 42) {
            disc(g, path[i].X, path[i].Y, 8, color);
            disc(g, path[i].X, path[i].Y, 4, ink(0xffffff));
        }
    }
    line(g, 1232, 1398, 2310, 1398, 2, ink(0xcbd8ef));
    constexpr PCWSTR labels[]{L"WAVE HEIGHT", L"PERIOD", L"WATER TEMP"};
    constexpr PCWSTR values[]{L"2.41 m", L"13.8 s", L"19.7 °C"};
    for (int i = 0; i < 3; ++i) {
        const float x = 1234.f + i*372;
        text(g, x, 1452, labels[i], 23, 0x5b7393, true);
        text(g, x, 1508, values[i], 52, 0x20365c, true);
    }
}

inline Image desktop()
{
    auto pixels = vitra::makeBackdrop(width, height, dpi);
    // Carry the existing demo's contour detail through the Dock's live strip.
    const auto band = vitra::makeBackdrop(width, 768, dpi);
    for (int y = 1536; y < height; ++y) {
        const unsigned w = std::min(256, y - 1536);
        for (int x = 0; x < width; ++x) {
            auto& a = pixels[y*width + x];
            const auto b = band[(y - 1536)*width + x];
            const auto blend = [&](unsigned mask) { return (((a&mask)*(256-w) + (b&mask)*w) >> 8) & mask; };
            a = 0xff000000u | blend(0x00ff00ffu) | blend(0x0000ff00u);
        }
    }
    Bitmap target(width, height, width*4, PixelFormat32bppPARGB, reinterpret_cast<BYTE*>(pixels.data()));
    Graphics g(&target);
    g.SetPageUnit(UnitPixel);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    int index = 0;
    for (auto title : {L"Research", L"Audio", L"Frames", L"Sources", L"Reports", L"Archive"}) {
        const float y = 98.f + 187 * index++;
        box(g, {66, y, 44, 32}, 6, ink(0xffde96), ink(0xffb13a));
        box(g, {66, y+12, 90, 62}, 8, ink(0xffe68e), ink(0xffa738));
        line(g, 74, y+22, 149, y+22, 4, ink(0xffffff, 141));
        text(g, 58, y+90, title, 25, 0xf2f8ff);
    }
    editor(g);
    player(g);
    worksheet(g);
    SolidBrush strip(ink(0x0b122a, 221));
    g.FillRectangle(&strip, 0, height-taskbar, width, taskbar);
    text(g, 52, 2094, L"VITRA      /      SYNTHETIC DESKTOP", 25, 0xacd8ff, true);
    text(g, 1530, 2094, L"Studio                Notebook                Film room                Files", 27, 0xe3ecff);
    line(g, 1724, 2154, 1864, 2154, 5, ink(0x58e1ff));
    text(g, 3448, 2094, L"3840 × 2160         14:26", 27, 0xe3ecff);
    g.Flush(FlushIntentionSync);
    return pixels;
}
} // namespace synthetic4k
