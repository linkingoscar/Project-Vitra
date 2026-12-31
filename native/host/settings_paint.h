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
constexpr int left = 204, right = width - 26, rowHeight = 48;
enum {
    Title = 2120, GroupA, GroupB, Feedback, Brand, Product, Session, Hint, PresetTag,
    Label = 2130, Reading = 2140, Alignment = 2150, Visibility
};
constexpr COLORREF primary = RGB(25, 41, 75), secondary = RGB(69, 89, 124);
constexpr COLORREF blue = RGB(42, 74, 180), muted = RGB(111, 129, 155);

// Two sections, six rows on each page. The heading and dividers share
// these measurements with the native controls and keyboard focus rings.
inline int rowTop(int row, bool dock)
{
    return 100 + row * rowHeight + (row >= (dock ? 4 : 3) ? 46 : 0);
}

inline void setup(Graphics& g, float scale)
{
    g.SetPageUnit(UnitPixel);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.ScaleTransform(scale, scale);
}

inline void sheet(Graphics& g, RectF r, float radius, int strength = 200)
{
    box(g, {r.X, r.Y + 3, r.Width, r.Height}, radius, ink(0x537dba, 12), ink(0x6c7cb5, 18));
    box(g, r, radius, ink(0xffffff, strength + 25), ink(0xfcfeff, strength));
    edge(g, r, radius, ink(0xffffff, 230), 1.35f);
}

inline void backdrop(Graphics& g, bool dock, bool live)
{
    LinearGradientBrush mist(PointF(0, 0), PointF(360, height), ink(0xe8f8ff), ink(0xeceeff));
    mist.SetWrapMode(WrapModeTileFlipXY);
    g.FillRectangle(&mist, 0, 0, width, height);
    // A light-catching stack of glass panes on the navigation rail.
    // Render once per layout/page change, even during continuous previews.
    const auto saved = g.Save();
    g.SetClip(RectF(0, 0, rail, height));
    LinearGradientBrush sky(PointF(0, 0), PointF(65, height), ink(0xd4f0ff), ink(0xd8ddff));
    g.FillRectangle(&sky, 0, 0, rail, height);
    for (int i = 0; i < 3; ++i) {
        const auto transform = g.Save();
        g.TranslateTransform(111.f - 28.f * i, 292.f + i * 34.f);
        g.RotateTransform(31.f - i * 25.f);
        const RectF pane(-68, -52, 136, 104);
        box(g, pane, 25, ink(i == 0 ? 0x69e5f5 : i == 1 ? 0xc4b7ff : 0xf6ffff, 158),
            ink(i == 0 ? 0x7baaff : i == 1 ? 0x8d93ff : 0x8ae0ff, 133));
        edge(g, pane, 25, ink(0xffffff, 209), 1.6f);
        line(g, -42, -49, 19, -49, 1, ink(0xffffff, 130));
        g.Restore(transform);
    }
    LinearGradientBrush veil(PointF(0, 375), PointF(0, 477), ink(0xe1e8ff, 0), ink(0xe1e8ff));
    g.FillRectangle(&veil, 0, 375, rail, 102);
    SolidBrush foot(ink(0xe1e8ff));
    g.FillRectangle(&foot, 0, 477, rail, height - 477);
    g.Restore(saved);
    line(g, rail, 0, rail, height, 1.5f, ink(0xffffff, 230));
    line(g, 22, 79, rail - 22, 79, 1, ink(0x95b0cc, 105));
    disc(g, 28, 490, 7.f, ink(live ? 0x31b78a : 0x8b90b8, 40));
    disc(g, 28, 490, 3.8f, ink(live ? 0x128465 : 0x7075a0));
    const int middle = dock ? 4 : 3;
    for (const int first : {0, middle}) {
        const int end = first == 0 ? middle : 6;
        sheet(g, {left, float(rowTop(first, dock)), right - left, float((end - first) * rowHeight)}, 17);
        for (int row = first + 1; row < end; ++row) {
            const float top = float(rowTop(row, dock));
            line(g, left + 18, top, right - 18, top, 1.f, ink(0xdbe5f1, 196));
        }
    }
    if (dock) {
        for (const int row : {0, 5}) {
            const float y = float(rowTop(row, true) + 6);
            box(g, {336, y, 360, 36}, 11, ink(0xe4ecfc), ink(0xeaf0fc));
        }
    }
    line(g, left, 477, right, 477, 1, ink(0xcbd8ed));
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
    line(g, leftX, cy, rightX, cy, 5, ink(0xdce5f4));
    if (enabled && cx > leftX) {
        LinearGradientBrush filled(PointF(leftX, cy), PointF(rightX, cy), ink(0x389eff), ink(0x7866ed));
        Pen accent(&filled, 5.f);
        accent.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
        g.DrawLine(&accent, leftX, cy, cx, cy);
    }
    if (enabled && hot) disc(g, cx, cy, 13, ink(0x448bf7, 34));
    disc(g, cx, cy + 1.6f, 9, ink(0x364e91, 30));
    disc(g, cx, cy, 9, ink(enabled ? 0xacc5fb : 0xd2dbeb));
    disc(g, cx, cy, 8, ink(0xffffff));
    disc(g, cx, cy, hot ? 5.2f : 4.3f, ink(enabled ? 0x436be8 : 0xb1bfd0));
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
    const bool enabled = IsWindowEnabled(child) != FALSE;
    const bool checked = SendMessageW(child, BM_GETCHECK, 0, 0) == BST_CHECKED;
    const bool pressed = (SendMessageW(child, BM_GETSTATE, 0, 0) & BST_PUSHED) != 0;
    const bool navigation = id == Editor::MaterialPage || id == Editor::DockPage;
    const bool action = id == Editor::Apply;
    const bool choice = (id >= Editor::AlignCenter && id <= Editor::AlignRight) ||
                        (id >= Editor::Always && id <= Editor::Avoid);
    const RectF bounds(1.5f, 1.5f, w - 3, h - 3);
    COLORREF text = enabled ? primary : muted;
    if (action && enabled) {
        box(g, bounds, 11, ink(hot ? 0x4678fb : 0x537efa), ink(pressed ? 0x2744ad : 0x4157d3));
        edge(g, bounds, 11, ink(0x304ccc, 168), 1);
        text = RGB(255, 255, 255);
    } else if (checked || id == Editor::Cancel || hot || pressed) {
        box(g, bounds, choice ? 8.f : 11.f, ink(0xffffff, 233), ink(0xffffff, pressed ? 118 : 185));
        edge(g, bounds, choice ? 8.f : 11.f, ink(checked ? 0xa8c5fd : 0xc1cfe7), 1);
        if (checked) text = blue;
    }
    if (navigation)
        navGlyph(g, 25, h / 2, id == Editor::DockPage,
                 ink(!enabled ? 0x94a4b9 : checked ? 0x3e65da : 0x50638b));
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
