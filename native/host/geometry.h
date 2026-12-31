#pragma once

#include <windows.h>
#include "render/corner_profile.h"

#include <algorithm>
#include <cmath>

namespace vitra {

// Physical pixels relative to the canvas or the captured monitor. The panel excludes its shadow.
struct Geometry {
    RECT area{};
    RECT panel{};
    float scale{};
    float radiusDip{38.f};
    float workScale{}; // Monitor scale before fitting the Dock to a narrow workspace.
    bool dock{};
    unsigned dockEdge{}; // Bottom, top, left, right. Ignored for movable panels.

    void layout(int w, int h, float dpiScale)
    {
        scale = dpiScale > 0 ? dpiScale : 1.0f;
        const LONG left = std::min<LONG>(px(20), std::max(0, w));
        const LONG top = std::min<LONG>(px(74), std::max(0, h));
        area = {left, top, std::max(left, w - px(20)), std::max(top, h - px(92))};
        layoutArea(area, scale);
    }

    void layoutArea(RECT work, float dpiScale)
    {
        scale = dpiScale > 0 ? dpiScale : 1.0f;
        area = work;
        if (!widthDip)
            reset();
        else
            fit();
    }

    void reset()
    {
        centerX = centerY = 0.5;
        widthDip = 440;
        heightDip = 250;
        fit();
    }

    int radius(float dip) const
    {
        const auto radiusPx = px(std::clamp(dip, 0.f, 64.f));
        return static_cast<int>(std::min(radiusPx, std::min(width(panel), height(panel)) / 2));
    }

    int radius() const { return radius(radiusDip); }

    int hit(POINT p) const
    {
        const LONG x = p.x - panel.left, y = p.y - panel.top;
        const LONG w = width(panel), h = height(panel);
        if (x < 0 || y < 0 || x >= w || y >= h)
            return HTTRANSPARENT;
        const auto profile = atrium::CornerFor(float(w), float(h), float(radius()));
        if (atrium::CornerCoverage(float(x) + 0.5f, float(y) + 0.5f, float(w), float(h), profile) < 0.5f)
            return HTTRANSPARENT;

        const LONG dx = std::min(x, w - 1 - x), dy = std::min(y, h - 1 - y);
        const bool left = x < w / 2, top = y < h / 2;
        const LONG corner = px(!left && !top ? 35 : 26); // Include the entire resize grip.
        if (dx < corner && dy < corner)
            return top ? (left ? HTTOPLEFT : HTTOPRIGHT) : (left ? HTBOTTOMLEFT : HTBOTTOMRIGHT);
        if (dx < px(9)) return left ? HTLEFT : HTRIGHT;
        if (dy < px(9)) return top ? HTTOP : HTBOTTOM;
        return HTCAPTION;
    }

    // Deltas are measured from pointer-down, never from the previous move.
    void drag(RECT initial, int hitCode, int dx, int dy)
    {
        if (initial.left < area.left || initial.top < area.top || initial.right > area.right ||
            initial.bottom > area.bottom || width(initial) < minWidth() || height(initial) < minHeight())
            return;
        RECT r = initial;
        if (hitCode == HTCAPTION) {
            const LONG x = std::clamp<LONG>(dx, area.left - r.left, area.right - r.right);
            const LONG y = std::clamp<LONG>(dy, area.top - r.top, area.bottom - r.bottom);
            r = {r.left + x, r.top + y, r.right + x, r.bottom + y};
        } else if (hitCode >= HTLEFT && hitCode <= HTBOTTOMRIGHT) {
            if (hitCode == HTLEFT || hitCode == HTTOPLEFT || hitCode == HTBOTTOMLEFT)
                r.left = std::clamp(r.left + dx, area.left, r.right - minWidth());
            if (hitCode == HTRIGHT || hitCode == HTTOPRIGHT || hitCode == HTBOTTOMRIGHT)
                r.right = std::clamp(r.right + dx, r.left + minWidth(), area.right);
            if (hitCode == HTTOP || hitCode == HTTOPLEFT || hitCode == HTTOPRIGHT)
                r.top = std::clamp(r.top + dy, area.top, r.bottom - minHeight());
            if (hitCode == HTBOTTOM || hitCode == HTBOTTOMLEFT || hitCode == HTBOTTOMRIGHT)
                r.bottom = std::clamp(r.bottom + dy, r.top + minHeight(), area.bottom);
        } else {
            return;
        }
        remember(r);
    }

    void zoom(POINT anchor, float factor)
    {
        if (factor <= 0 || !std::isfinite(factor) || !width(panel) || !height(panel))
            return;
        const double w = width(panel), h = height(panel);
        const double f = std::clamp<double>(factor, std::max(minWidth() / w, minHeight() / h),
                                            std::min(width(area) / w, height(area) / h));
        const LONG nw = std::lround(w * f), nh = std::lround(h * f);
        const LONG x = anchor.x - std::lround((anchor.x - panel.left) * (nw / w));
        const LONG y = anchor.y - std::lround((anchor.y - panel.top) * (nh / h));
        remember(place(x, y, nw, nh));
    }

private:
    // Preserve user intent through DPI changes and transiently small windows.
    double centerX{}, centerY{}, widthDip{}, heightDip{};
    static LONG width(RECT r) { return r.right - r.left; }
    static LONG height(RECT r) { return r.bottom - r.top; }
    LONG px(double dip) const { return std::lround(dip * scale); }
    LONG minWidth() const { return std::min(px(230), width(area)); }
    LONG minHeight() const { return std::min(px(138), height(area)); }

    RECT place(LONG x, LONG y, LONG w, LONG h) const
    {
        x = std::clamp(x, area.left, area.right - w);
        y = std::clamp(y, area.top, area.bottom - h);
        return {x, y, x + w, y + h};
    }

    void fit()
    {
        const LONG w = std::clamp(px(widthDip), minWidth(), width(area));
        const LONG h = std::clamp(px(heightDip), minHeight(), height(area));
        panel = place(area.left + std::lround(width(area) * centerX - w * 0.5),
                      area.top + std::lround(height(area) * centerY - h * 0.5), w, h);
    }

    void remember(RECT r)
    {
        if (!width(area) || !height(area)) return;
        panel = r;
        centerX = (r.left - area.left + width(r) * 0.5) / width(area);
        centerY = (r.top - area.top + height(r) * 0.5) / height(area);
        widthDip = double(width(r)) / scale;
        heightDip = double(height(r)) / scale;
    }
};

} // namespace vitra
