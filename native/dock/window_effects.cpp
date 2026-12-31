// Adapted from Atrium Desktop 8fda9ca3, native/core/render/genie_mesh.h
// (ComputeGenieRows) and native/core/ui/window_preview.cpp (thumbnail
// registration, sizing and lifetime). MIT, see third-party/atrium-dock/LICENSE.
// Copyright (c) 2026 wynter-yaxley and Atrium Desktop contributors.
#include "window_effects.h"
#include "layout.h"
#include "theme.h"

#include <dwmapi.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>

namespace vitra::dock {
namespace {
float smooth(float t)
{
    t = std::clamp(t, 0.f, 1.f);
    return t * t * (3 - 2 * t);
}

bool usable(HWND input, const IconSource& source)
{
    const auto h = source.hwnd;
    DWORD pid{}, affinity{}, cloaked{};
    return h && h != input && source.pid && source.token && GetWindowThreadProcessId(h, &pid) &&
           pid == source.pid && GetAncestor(h, GA_ROOT) == h && IsWindowVisible(h) &&
           (!GetWindowDisplayAffinity(h, &affinity) || affinity == WDA_NONE) &&
           SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && !cloaked;
}

bool excluded(HWND hwnd)
{
    DWORD mode{};
    return hwnd && GetWindowDisplayAffinity(hwnd, &mode) && mode == WDA_EXCLUDEFROMCAPTURE;
}

bool update(HTHUMBNAIL thumb, RECT rect, const RECT* crop = nullptr)
{
    DWM_THUMBNAIL_PROPERTIES p{};
    p.dwFlags = DWM_TNP_VISIBLE;
    p.fVisible = !IsRectEmpty(&rect);
    if (p.fVisible) {
        p.dwFlags |= DWM_TNP_RECTDESTINATION | DWM_TNP_OPACITY | DWM_TNP_SOURCECLIENTAREAONLY;
        p.rcDestination = rect;
        p.opacity = 255;
        if (crop) {
            p.dwFlags |= DWM_TNP_RECTSOURCE;
            p.rcSource = *crop;
        }
    }
    return SUCCEEDED(DwmUpdateThumbnailProperties(thumb, &p));
}
}

// Atrium's bend and delayed leading edge, reduced to bounded DWM strips.
// Transform only geometry so the window content stays upright on all edges.
genie::Strips genie::strips(RECT window, RECT tile, unsigned edge, float progress)
{
    Strips result{};
    if (IsRectEmpty(&window) || IsRectEmpty(&tile) || !std::isfinite(progress) || progress >= 1) return result;
    const atrium::EdgeFrame frame(layout::barEdge(edge), window);
    const auto icon = frame.FromArea(tile);
    const float end = (icon.top + icon.bottom) * .5f, mid = (icon.left + icon.right) * .5f;
    const float half = .35f * (icon.right - icon.left);
    const float bend = smooth(progress / .42f), slide = smooth((progress - .12f) / .88f);
    LONG previous{};
    for (int i = 0; i <= rows; ++i) {
        const float v = float(i) / rows;
        const float lead = smooth(slide * 1.9f - (1 - v) * .9f);
        const LONG level = std::max(previous, std::lround(std::lerp(v * frame.Across(), end, lead)));
        if (i && level > previous) {
            const float k = bend * smooth((previous + level) * .5f / std::max(1.f, end));
            const LONG left = std::lround((mid - half) * k);
            const LONG right = std::lround(std::lerp(frame.Along(), mid + half, k));
            if (right > left) result[i - 1] = frame.ToArea(RECT{left, previous, right, level});
        }
        previous = level;
    }
    return result;
}

struct WindowEffects::State {
    struct Card {
        IconSource source{};
        SIZE pixels{};
        RECT box{};
        wchar_t title[128]{};
    };
    HWND input{}, popup{};
    RECT tile{}, area{}, from{};
    unsigned edge{};
    bool flight{}, dismissed{};
    int count{}, hot{-1}, pressed{-1}, chosen{-1}, pad{}, label{};
    HFONT font{};
    ULONGLONG start{}, leftAt{}, lastCheck{}, flyingSince{};
    std::array<Card, 4> cards{};
    std::array<HTHUMBNAIL, genie::rows> thumbs{};
    genie::Strips crops{};

    ~State()
    {
        if (popup) ShowWindow(popup, SW_HIDE);
        for (auto h : thumbs) if (h) DwmUnregisterThumbnail(h);
        if (popup) DestroyWindow(popup);
        if (font) DeleteObject(font);
    }

    bool create(HWND owner, RECT icon, unsigned dockEdge, bool animation)
    {
        input = owner;
        tile = icon;
        edge = dockEdge;
        flight = animation;
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"VitraWindowEffects";
        wc.lpfnWndProc = proc;
        wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        const DWORD flags = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED |
                            (flight ? WS_EX_TRANSPARENT : 0);
        popup = CreateWindowExW(flags, wc.lpszClassName, L"琉境 · 窗口预览", WS_POPUP,
                                0, 0, 1, 1, input, nullptr, wc.hInstance, nullptr);
        if (!popup) return false;
        SetWindowLongPtrW(popup, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        if (!SetLayeredWindowAttributes(popup, 0, 255, LWA_ALPHA)) return false;
        return SetWindowDisplayAffinity(popup, WDA_EXCLUDEFROMCAPTURE) && excluded(popup);
    }

    bool show()
    {
        start = GetTickCount64();
        return excluded(popup) && IsWindowVisible(input) &&
               SetWindowPos(popup, HWND_TOPMOST, area.left, area.top, area.right - area.left,
                            area.bottom - area.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }

    bool previews(const std::vector<IconSource>& sources, float dpi)
    {
        MONITORINFO info{sizeof(info)};
        RECT panel{};
        if (!GetWindowRect(input, &panel) ||
            !GetMonitorInfoW(MonitorFromRect(&tile, MONITOR_DEFAULTTONEAREST), &info)) return false;
        const bool side = layout::vertical(edge);
        const auto direction = layout::popupEdge(edge);
        pad = std::max(3L, std::lround(8 * dpi));
        label = std::lround(24 * dpi);
        const auto space = lume_dock::SpaceInsideDock(info.rcWork, panel, direction, pad);
        const int width = std::min(std::lround(206 * dpi), space.right - space.left - 2 * pad);
        const int height = std::min(std::lround(142 * dpi), space.bottom - space.top - 2 * pad);
        if (width <= 4 * pad || height <= label + 4 * pad) return false;
        const int room = side ? (space.bottom - space.top - pad) / (height + pad) :
                                (space.right - space.left - pad) / (width + pad);
        for (const auto& source : sources) {
            if (count >= room || count == int(cards.size())) break;
            if (!usable(input, source) || std::any_of(cards.begin(), cards.begin() + count,
                [&](const Card& c) { return c.source.hwnd == source.hwnd; })) continue;
            auto& h = thumbs[count];
            if (FAILED(DwmRegisterThumbnail(popup, source.hwnd, &h))) continue;
            auto& card = cards[count];
            auto& size = card.pixels;
            if (FAILED(DwmQueryThumbnailSourceSize(h, &size)) || size.cx <= 0 || size.cy <= 0) {
                DwmUnregisterThumbnail(h);
                h = nullptr;
                continue;
            }
            card.source = source;
            // Across processes GetWindowText reads the caption without
            // sending a blocking WM_GETTEXT to the remote UI thread.
            if (source.pid != GetCurrentProcessId())
                GetWindowTextW(source.hwnd, card.title, ARRAYSIZE(card.title));
            const LONG x = pad + (side ? 0 : count * (width + pad));
            const LONG y = pad + (side ? count * (height + pad) : 0);
            card.box = {x, y, x + width, y + height};
            const double ratio = std::min(double(width - 2 * pad) / size.cx, double(height - label - 2 * pad) / size.cy);
            const LONG w = std::max(1L, std::lround(size.cx * ratio)), ht = std::max(1L, std::lround(size.cy * ratio));
            const LONG l = x + (width - w) / 2, t = y + (height - label - ht) / 2;
            if (!update(h, {l, t, l + w, t + ht})) return false;
            ++count;
        }
        if (!count) return false;
        const auto w = cards[count - 1].box.right + pad, h = cards[count - 1].box.bottom + pad;
        const auto origin = lume_dock::DockPopupOrigin(space, tile, direction, w, h);
        area = {origin.x, origin.y, origin.x + w, origin.y + h};
        font = CreateFontW(-std::lround(13 * dpi), 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
        auto region = CreateRoundRectRgn(0, 0, w + 1, h + 1, 4 * pad, 4 * pad);
        if (region && !SetWindowRgn(popup, region, FALSE)) DeleteObject(region);
        return show();
    }

    bool prepare(const IconSource& source)
    {
        cards[0].source = source;
        count = 1;
        if (!GetWindowRect(source.hwnd, &from) || IsRectEmpty(&from) ||
            MonitorFromWindow(source.hwnd, MONITOR_DEFAULTTONULL) != MonitorFromRect(&tile, MONITOR_DEFAULTTONEAREST) ||
            !UnionRect(&area, &from, &tile) || area.right - area.left > 16384 || area.bottom - area.top > 16384)
            return false;
        for (auto& h : thumbs)
            if (FAILED(DwmRegisterThumbnail(popup, source.hwnd, &h))) return false;
        SIZE size{};
        if (FAILED(DwmQueryThumbnailSourceSize(thumbs.front(), &size)) ||
            size.cx < genie::rows || size.cy < genie::rows) return false;
        crops = genie::strips({0, 0, size.cx, size.cy}, tile, edge, 0);
        OffsetRect(&from, -area.left, -area.top);
        OffsetRect(&tile, -area.left, -area.top);
        return render(0) && show();
    }

    bool render(float progress)
    {
        const auto strips = genie::strips(from, tile, edge, progress);
        // Clip the top-level window to the curved silhouette. No desktop
        // snapshot, application hooks or system animation setting changes.
        auto mask = CreateRectRgn(0, 0, 0, 0), part = CreateRectRgn(0, 0, 0, 0);
        bool ok = mask && part;
        int visible{};
        for (int i = 0; ok && i < genie::rows; ++i) {
            const auto& r = strips[i];
            ok = update(thumbs[i], r, &crops[i]);
            if (ok && !IsRectEmpty(&r)) {
                ++visible;
                ok = SetRectRgn(part, r.left, r.top, r.right, r.bottom) &&
                     CombineRgn(mask, mask, part, RGN_OR) != ERROR;
            }
        }
        if (part) DeleteObject(part);
        if (ok && visible && SetWindowRgn(popup, mask, FALSE)) return true;
        if (mask) DeleteObject(mask);
        return false;
    }

    bool advance()
    {
        if (dismissed || !popup || !IsWindowVisible(input) || IsIconic(input) || !IsWindowVisible(popup)) return false;
        const auto now = GetTickCount64();
        if (!flight && now - lastCheck < 64) return true;
        lastCheck = now;
        if (!excluded(popup)) return false;
        for (int i = 0; i < count; ++i)
            if (!usable(input, cards[i].source)) return false;
        if (flight) {
            // An app can veto SC_MINIMIZE or restore itself. Never hold a
            // cover over it indefinitely or issue the command a second time.
            if (!IsIconic(cards[0].source.hwnd)) return !flyingSince && now - start < 180;
            if (!flyingSince) flyingSince = now;
            return now - start < 650 && render(float(now - flyingSince) / 400.f);
        }
        POINT p{};
        if (now - start >= 30000 || !GetCursorPos(&p)) return false;
        if (PtInRect(&tile, p) || PtInRect(&area, p)) leftAt = 0;
        else if (!leftAt) leftAt = now;
        else if (now - leftAt > 320) return false;
        const auto hovered = hit({p.x - area.left, p.y - area.top});
        if (hot != hovered) {
            hot = hovered;
            InvalidateRect(popup, nullptr, FALSE);
        }
        return true;
    }

    int hit(POINT p) const
    {
        for (int i = 0; i < count; ++i) if (PtInRect(&cards[i].box, p)) return i;
        return -1;
    }

    void paint(HDC dc) const
    {
        const auto& c = theme::colors();
        RECT bounds{};
        GetClientRect(popup, &bounds);
        const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
        SetDCBrushColor(dc, c.panel);
        FillRect(dc, &bounds, brush);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, c.text);
        if (font) SelectObject(dc, font);
        for (int i = 0; i < count; ++i) {
            const auto& card = cards[i];
            SetDCBrushColor(dc, i == hot ? c.selection : c.card);
            FillRect(dc, &card.box, brush);
            RECT text{card.box.left + pad, card.box.bottom - label - pad, card.box.right - pad, card.box.bottom - pad};
            DrawTextW(dc, card.title[0] ? card.title : L"窗口", -1, &text,
                      DT_NOPREFIX | DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        }
    }

    static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
    {
        auto* s = reinterpret_cast<State*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!s) return DefWindowProcW(hwnd, msg, w, l);
        if (msg == WM_NCDESTROY) s->popup = nullptr;
        if (msg == WM_CLOSE) { s->dismissed = true; return 0; }
        if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
        if (msg == WM_NCHITTEST && s->flight) return HTTRANSPARENT;
        if (msg == WM_PAINT) {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            if (!s->flight) s->paint(dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        if (!s->flight && !s->dismissed && (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP)) {
            const int i = s->hit({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
            if (msg == WM_LBUTTONDOWN) s->pressed = i;
            else {
                if (i >= 0 && i == s->pressed && usable(s->input, s->cards[i].source)) {
                    s->chosen = i;
                    s->dismissed = true;
                    PostMessageW(s->input, selected, WPARAM(s->cards[i].source.token), 0);
                }
                s->pressed = -1;
            }
            return 0;
        }
        return DefWindowProcW(hwnd, msg, w, l);
    }
};

WindowEffects::WindowEffects() = default;
WindowEffects::~WindowEffects() = default;
void WindowEffects::close() { state.reset(); }

bool WindowEffects::consumeSelection(WPARAM token)
{
    // A posted message alone is not authority to activate a window. Consume
    // only the click still attached to this exact thumbnail and Catalog ID.
    if (!state || state->chosen < 0 || !excluded(state->popup)) return false;
    const auto& source = state->cards[state->chosen].source;
    if (source.token != token || !usable(state->input, source)) return false;
    close();
    return true;
}

bool WindowEffects::preview(HWND input, const std::vector<IconSource>& sources, RECT tile, unsigned edge, float dpi)
{
    close();
    if (sources.empty() || !IsWindowVisible(input) || IsRectEmpty(&tile) ||
        !std::isfinite(dpi) || dpi <= 0 || dpi > 8) return false;
    auto next = std::make_unique<State>();
    if (!next->create(input, tile, edge, false) || !next->previews(sources, dpi)) return false;
    state = std::move(next);
    return true;
}

bool WindowEffects::minimize(HWND input, IconSource source, RECT tile, unsigned edge, float dpi)
{
    close();
    const auto valid = [&] {
        return IsWindowVisible(input) && usable(input, source) && !IsIconic(source.hwnd) &&
               IsWindowEnabled(source.hwnd) && (GetWindowLongPtrW(source.hwnd, GWL_STYLE) & WS_MINIMIZEBOX);
    };
    if (!valid()) return false;
    BOOL animate{};
    if (dpi > 0 && std::isfinite(dpi) && !IsRectEmpty(&tile) && !theme::colors().contrast &&
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0) && animate) {
        auto next = std::make_unique<State>();
        if (next->create(input, tile, edge, true) && next->prepare(source)) state = std::move(next);
    }
    if (valid() && PostMessageW(source.hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0)) return true;
    close();
    return false;
}

void WindowEffects::tick()
{
    if (state && !state->advance()) close();
}

} // namespace vitra::dock
