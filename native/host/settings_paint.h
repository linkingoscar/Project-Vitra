// SPDX-License-Identifier: AGPL-3.0-only
// Adapted from Lume Desktop, Copyright (C) 2026 Lume 作者, 1883ecf9,
// settings-shell/ui/settings_rows.cpp (group and track layout) and
// settings_canvas.cpp (toggle and segmented selection). Draw using Vitra's
// existing Dock primitives, retaining actual Windows controls for input.
#pragma once

#include "material_editor.h"
#include "visuals.h"
#include <commctrl.h>
#include <cmath>

namespace vitra::settings {
using namespace vitra::visuals;
using Editor = MaterialEditor;
constexpr int width = 740, height = 550, rail = 178;
constexpr int left = 204, right = width - 26;
enum {
    Title = 2120, GroupA, GroupB, Feedback, Brand, Product, Session, Hint, PresetTag,
    Label = 2130, Reading = 2140, Alignment = 2150, Visibility, Appearance, EdgeLabel, Behavior
};

constexpr int rowHeight(bool dock) { return dock ? 36 : 48; }
inline int rowTop(int row, bool dock)
{
    if (dock) return 96 + row * rowHeight(true) + (row >= 5 ? 34 : 0);
    return 100 + row * rowHeight(false) + (row >= 3 ? 46 : 0);
}

inline void setup(Graphics& g, float scale)
{
    g.SetPageUnit(UnitPixel);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.ScaleTransform(scale, scale);
}

inline void sheet(Graphics& g, RectF r, float radius, int strength = 200)
{
    const auto& c = theme::colors();
    box(g, {r.X, r.Y + 3, r.Width, r.Height}, radius, ink(0x121742, 11), ink(0x101347, c.dim ? 52 : 17));
    box(g, r, radius, brush(c.card, BYTE(strength + 25)), brush(c.card, BYTE(strength)));
    edge(g, r, radius, ink(0xffffff, c.dim ? 38 : 230), 1.25f);
}

inline void backdrop(Graphics& g, bool dock, bool live)
{
    const auto& c = theme::colors();
    LinearGradientBrush mist(PointF(0, 0), PointF(360, height),
                             ink(c.dim ? 0x11253d : 0xe8f8ff), ink(c.dim ? 0x191b36 : 0xeceeff));
    mist.SetWrapMode(WrapModeTileFlipXY);
    g.FillRectangle(&mist, 0, 0, width, height);
    // A light-catching stack of glass panes on the navigation rail.
    // Render once per layout/page change, even during continuous previews.
    const auto saved = g.Save();
    g.SetClip(RectF(0, 0, rail, height));
    LinearGradientBrush sky(PointF(0, 0), PointF(65, height),
                            ink(c.dim ? 0x153657 : 0xd4f0ff), ink(c.dim ? 0x282449 : 0xd8ddff));
    g.FillRectangle(&sky, 0, 0, rail, height);
    for (int i = 0; i < 3; ++i) {
        const auto transform = g.Save();
        g.TranslateTransform(111.f - 28.f * i, 292.f + i * 34.f);
        g.RotateTransform(31.f - i * 25.f);
        const RectF pane(-68, -52, 136, 104);
        box(g, pane, 25, ink(i == 0 ? 0x69e5f5 : i == 1 ? 0xc4b7ff : 0xf6ffff, c.dim ? 99 : 158),
            ink(i == 0 ? 0x7baaff : i == 1 ? 0x8d93ff : 0x8ae0ff, c.dim ? 42 : 133));
        edge(g, pane, 25, ink(0xffffff, c.dim ? 138 : 209), 1.6f);
        line(g, -42, -49, 19, -49, 1, ink(0xffffff, 130));
        g.Restore(transform);
    }
    const auto base = c.dim ? 0x1a203d : 0xe1e8ff;
    LinearGradientBrush veil(PointF(0, 375), PointF(0, 477), ink(base, 0), ink(base));
    g.FillRectangle(&veil, 0, 375, rail, 102);
    SolidBrush foot(ink(base));
    g.FillRectangle(&foot, 0, 477, rail, height - 477);
    g.Restore(saved);
    line(g, rail, 0, rail, height, 1.5f, ink(0xffffff, c.dim ? 42 : 230));
    line(g, 22, 79, rail - 22, 79, 1, ink(0x95b0cc, 105));
    disc(g, 28, 490, 7.f, ink(live ? 0x31b78a : 0x8b90b8, 40));
    disc(g, 28, 490, 3.8f, ink(live ? (c.dim ? 0x53f2bf : 0x128465) : (c.dim ? 0xbbb3ff : 0x7075a0)));
    const int middle = dock ? 5 : 3;
    for (const int first : {0, middle}) {
        const int end = first == 0 ? middle : (dock ? 9 : 6);
        sheet(g, {left, float(rowTop(first, dock)), right - left, float((end - first) * rowHeight(dock))}, 17);
        for (int row = first + 1; row < end; ++row) {
            const float top = float(rowTop(row, dock));
            line(g, left + 18, top, right - 18, top, 1.f, brush(c.divider, 184));
        }
    }
    if (dock) {
        for (const int row : {0, 4, 5, 7, 8}) {
            const float y = float(rowTop(row, true));
            box(g, {336, y, 360, 36}, 11, brush(c.panel), brush(c.panel, 210));
        }
    }
    line(g, left, 477, right, 477, 1, brush(c.divider));
}

inline bool trackId(int id)
{
    return (id >= Editor::Transparency && id <= Editor::Radius) ||
           (id >= Editor::IconSize && id <= Editor::Intensity);
}

inline void slider(Graphics& g, HWND child, float w, float h, float scale, bool hot)
{
    const bool enabled = IsWindowEnabled(child) != FALSE;
    RECT thumb{};
    SendMessageW(child, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumb));
    const float leftX = 10.f, rightX = w - leftX;
    const float cx = std::clamp((thumb.left + thumb.right) / (2.f * scale), leftX, rightX);
    const float cy = h / 2;
    const auto& c = theme::colors();
    line(g, leftX, cy, rightX, cy, 5, brush(c.track));
    if (enabled && cx > leftX) {
        LinearGradientBrush filled(PointF(leftX, cy), PointF(rightX, cy),
                                    ink(c.dim ? 0x56ddff : 0x389eff), ink(c.dim ? 0xad97ff : 0x7866ed));
        Pen accent(&filled, 5.f);
        accent.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
        g.DrawLine(&accent, leftX, cy, cx, cy);
    }
    if (enabled && hot) disc(g, cx, cy, 13, ink(0x448bf7, 34));
    disc(g, cx, cy + 1.6f, 9, ink(0x364e91, 30));
    disc(g, cx, cy, 9, brush(enabled ? c.outline : c.track));
    disc(g, cx, cy, 8, brush(c.card));
    disc(g, cx, cy, hot ? 5.2f : 4.3f, brush(enabled ? c.accent : c.muted));
}

inline void navGlyph(Graphics& g, float x, float y, bool dock, Color color)
{
    if (dock) {
        edge(g, {x - 10, y - 7, 20, 14}, 4, color, 1.7f);
        for (int i = -1; i <= 1; ++i) disc(g, x + i * 5.f, y + 1, 1.6f, color);
    } else {
        edge(g, {x - 9, y - 9, 14, 14}, 4, color, 1.7f);
        edge(g, {x - 4, y - 4, 14, 14}, 4, color, 1.7f);
    }
}

inline COLORREF button(Graphics& g, HWND child, int id, float w, float h, bool hot)
{
    const auto& c = theme::colors();
    const bool enabled = IsWindowEnabled(child) != FALSE;
    const bool checked = SendMessageW(child, BM_GETCHECK, 0, 0) == BST_CHECKED;
    const bool pressed = (SendMessageW(child, BM_GETSTATE, 0, 0) & BST_PUSHED) != 0;
    const bool navigation = id == Editor::MaterialPage || id == Editor::DockPage;
    const bool action = id == Editor::Apply;
    const bool themeChoice = id >= Editor::ThemeLight && id <= Editor::ThemeSystem;
    const bool choice = themeChoice || (id >= Editor::EdgeBottom && id <= Editor::EdgeRight) ||
                        (id >= Editor::Cycle && id <= Editor::Thumbnails) || (id >= Editor::AlignCenter && id <= Editor::AlignRight) ||
                        (id >= Editor::Always && id <= Editor::Avoid);
    const RectF bounds(1.5f, 1.5f, w - 3, h - 3);
    COLORREF text = enabled ? c.text : c.muted;
    if (action && enabled) {
        box(g, bounds, 11, ink(hot ? 0x4678fb : 0x537efa), ink(pressed ? 0x2744ad : 0x4157d3));
        edge(g, bounds, 11, ink(0x304ccc, 168), 1);
        text = RGB(255, 255, 255);
    } else if (checked || id == Editor::Cancel || hot || pressed) {
        const auto fill = checked && c.dim ? c.selection : c.card;
        box(g, bounds, choice ? 8.f : 11.f, brush(fill, 248), brush(pressed ? c.press : fill, 212));
        edge(g, bounds, choice ? 8.f : 11.f, brush(checked ? c.outline : c.divider), 1);
        if (checked) text = c.accent;
    }
    if (navigation)
        navGlyph(g, 25, h / 2, id == Editor::DockPage, brush(!enabled ? c.muted : checked ? c.accent : c.secondary));
    if (themeChoice) {
        // A split disc identifies the system option without relying on its color alone.
        const float center = id == Editor::ThemeSystem ? 22.f : 34.f;
        const auto day = ink(0xe0f7ff), night = ink(0x202545);
        disc(g, center, h / 2, 7.5f, brush(c.outline));
        disc(g, center, h / 2, 6.5f, id == Editor::ThemeDark ? night : day);
        if (id == Editor::ThemeSystem) {
            SolidBrush shade(night);
            g.FillPie(&shade, RectF(center - 6.5f, h / 2 - 6.5f, 13, 13), -90, 180);
        }
    }
    if (id == Editor::Compare) {
        // Lume's Toggle geometry, with the native checkbox as state owner.
        constexpr float trackWidth = 36, trackHeight = 20;
        const float y = h * .5f, x = w - trackWidth - 9;
        const float knob = x + trackHeight / 2 + (trackWidth - trackHeight) * (checked ? 1.f : 0.f);
        box(g, {x, y - trackHeight / 2, trackWidth, trackHeight}, trackHeight / 2,
            ink(checked ? 0x567df7 : 0x9cafca), ink(checked ? 0x4a67e4 : 0xa8bada));
        disc(g, knob, y, 7.3f, ink(0xffffff));
    }
    return text;
}
} // namespace vitra::settings
