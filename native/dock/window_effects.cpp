// Adapted from Atrium Desktop 8fda9ca3, native/core/render/genie_mesh.h
// (ComputeGenieRows, GenieTimingForSpeed) and native/core/ui/window_preview.cpp (thumbnail
// registration, sizing and lifetime). MIT, see third-party/atrium-dock/LICENSE.
// Copyright (c) 2026 wynter-yaxley and Atrium Desktop contributors.
#include "window_effects.h"
#include "layout.h"
#include "visuals.h"
#include "lume_dock_spring.h"

#include <dwmapi.h>
#include <uxtheme.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>

namespace vitra::dock {
namespace {
using lume::platform::windows::AnimationSeconds;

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

// Atrium's SetWindows crops the invisible resize border before computing
// aspect ratios. DWM may report source and frame sizes at different DPIs.
RECT visibleCrop(HWND window, SIZE pixels)
{
    const RECT whole{0, 0, pixels.cx, pixels.cy};
    RECT outer{}, frame{};
    if (IsIconic(window) || !GetWindowRect(window, &outer) || IsRectEmpty(&outer) ||
        FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof(frame)))) return whole;
    const auto map = [](LONG p, LONG start, LONG end, LONG span) {
        return std::clamp(std::lround((double(p) - start) * span / (double(end) - start)), 0L, span);
    };
    RECT crop{map(frame.left, outer.left, outer.right, pixels.cx), map(frame.top, outer.top, outer.bottom, pixels.cy),
              map(frame.right, outer.left, outer.right, pixels.cx), map(frame.bottom, outer.top, outer.bottom, pixels.cy)};
    return IsRectEmpty(&crop) ? whole : crop;
}

bool update(HTHUMBNAIL thumb, RECT rect, const RECT* crop = nullptr)
{
    DWM_THUMBNAIL_PROPERTIES p{};
    p.dwFlags = DWM_TNP_VISIBLE;
    p.fVisible = !IsRectEmpty(&rect);
    if (p.fVisible) {
        p.dwFlags |= DWM_TNP_RECTDESTINATION;
        p.rcDestination = rect;
        if (crop) {
            p.dwFlags |= DWM_TNP_RECTSOURCE | DWM_TNP_OPACITY | DWM_TNP_SOURCECLIENTAREAONLY;
            p.rcSource = *crop;
            p.opacity = 255;
        }
    }
    return SUCCEEDED(DwmUpdateThumbnailProperties(thumb, &p));
}
}

// Keep the full Atrium row count for large sources. A small window should
// neither pay for 48 thumbnails nor split a pixel between multiple rows.
int genie::sliceCount(RECT source, unsigned edge)
{
    if (IsRectEmpty(&source)) return 0;
    const int span = layout::vertical(edge) ? source.right - source.left : source.bottom - source.top;
    return std::min(span, std::clamp(1 + (span - 1) / 36, 12, rows));
}

// Atrium's bend and delayed leading edge, reduced to bounded DWM strips.
// Transform only geometry so the window content stays upright on all edges.
genie::Strips genie::strips(RECT window, RECT tile, unsigned edge, float progress, int slices)
{
    Strips result{};
    if (IsRectEmpty(&window) || IsRectEmpty(&tile) || !std::isfinite(progress) || progress >= 1 ||
        slices < 1 || slices > rows) return result;
    const atrium::EdgeFrame frame(layout::barEdge(edge), window);
    const auto icon = frame.FromArea(tile);
    const float end = (icon.top + icon.bottom) * .5f, mid = (icon.left + icon.right) * .5f;
    const float half = .35f * (icon.right - icon.left);
    const float bend = smooth(progress / .42f), slide = smooth((progress - .12f) / .88f);
    LONG previous{};
    for (int i = 0; i <= slices; ++i) {
        const float v = float(i) / slices;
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

HRGN genie::silhouette(const Strips& strips, unsigned edge)
{
    // One region submission per distinct silhouette, no per-slice GDI
    // handles or incremental OR operations. RGNDATA expects disjoint rows,
    // sorted from top to bottom. Transpose side Docks after packing.
    struct Data {
        RGNDATAHEADER header{};
        RECT bands[rows]{};
    } data{};
    auto& h = data.header;
    h.dwSize = sizeof(h);
    h.iType = RDH_RECTANGLES;
    const bool transpose = layout::vertical(edge);
    const bool reverse = edge == 1 || edge == 2;
    for (int i = 0; i < rows; ++i) {
        RECT r = strips[reverse ? rows - 1 - i : i];
        if (r.right <= r.left || r.bottom <= r.top) continue;
        if (transpose) r = {r.top, r.left, r.bottom, r.right};
        if (!h.nCount) h.rcBound = r;
        else {
            h.rcBound.left = std::min(h.rcBound.left, r.left);
            h.rcBound.right = std::max(h.rcBound.right, r.right);
            h.rcBound.bottom = r.bottom;
            auto& prev = data.bands[h.nCount - 1];
            if (prev.bottom == r.top && prev.left == r.left && prev.right == r.right) {
                prev.bottom = r.bottom;
                continue;
            }
        }
        data.bands[h.nCount++] = r;
    }
    if (!h.nCount) return nullptr;
    h.nRgnSize = h.nCount * sizeof(RECT);
    const XFORM swapAxes{0, 1, 1, 0, 0, 0};
    return ExtCreateRegion(transpose ? &swapAxes : nullptr, h.dwSize + h.nRgnSize,
                           reinterpret_cast<const RGNDATA*>(&data));
}

struct WindowEffects::State {
    struct Card {
        IconSource source{};
        SIZE pixels{};
        RECT box{}, crop{};
        wchar_t title[128]{};
    };
    HWND input{}, popup{};
    RECT tile{}, area{}, from{};
    unsigned edge{};
    bool flight{}, dismissed{}, entering{}, tracking{}, rendered{};
    int count{}, slices{}, hot{-1}, pressed{-1}, chosen{-1}, pad{}, label{};
    HFONT font{};
    double start{}, leftAt{}, lastCheck{}, flyingSince{}, lastRefresh{}, lastRender{}, selectionUntil{};
    BYTE opacity{255};
    std::array<Card, 4> cards{};
    std::array<HTHUMBNAIL, genie::rows> thumbs{};
    genie::Strips crops{}, previous{};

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
        start = lastRefresh = AnimationSeconds();
        return excluded(popup) && IsWindowVisible(input) &&
               SetWindowPos(popup, HWND_TOPMOST, area.left, area.top, area.right - area.left,
                            area.bottom - area.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }

    bool fade(BYTE value)
    {
        if (value == opacity) return true;
        if (!SetLayeredWindowAttributes(popup, 0, value, LWA_ALPHA)) return false;
        opacity = value;
        return true;
    }

    bool fit(int index)
    {
        auto& card = cards[index];
        const auto& box = card.box;
        const LONG width = box.right - box.left, height = box.bottom - box.top - label;
        const LONG cx = card.crop.right - card.crop.left, cy = card.crop.bottom - card.crop.top;
        const double ratio = std::min(double(width - 2 * pad) / cx, double(height - 2 * pad) / cy);
        const LONG w = std::max(1L, std::lround(cx * ratio)), ht = std::max(1L, std::lround(cy * ratio));
        const LONG x = box.left + (width - w) / 2, y = box.top + (height - ht) / 2;
        return update(thumbs[index], {x, y, x + w, y + ht}, &card.crop);
    }

    bool previews(const std::vector<IconSource>& sources, float dpi, bool reduced)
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
        const LONG spanX = space.right - space.left, spanY = space.bottom - space.top;
        const LONG minH = std::max(5L * pad, std::lround(56 * dpi));
        if (spanX < minH + 4 * pad || spanY < minH + 4 * pad + label) return false;
        const int room = side ? (spanY - pad) / (minH + label + 3 * pad) : (spanX - pad) / (minH + 3 * pad);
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
            card.crop = visibleCrop(source.hwnd, size);
            // Across processes GetWindowText reads the caption without
            // sending a blocking WM_GETTEXT to the remote UI thread.
            if (source.pid != GetCurrentProcessId())
                GetWindowTextW(source.hwnd, card.title, ARRAYSIZE(card.title));
            ++count;
        }
        if (!count) return false;
        // Atrium WindowPreview::Layout. Preserve a common picture height and
        // shrink the whole row before dropping cards on a narrow workspace.
        LONG imageH = std::min(std::lround(112 * dpi),
            (spanY - pad) / (side ? count : 1) - label - 3 * pad);
        std::array<LONG, 4> widths{};
        LONG widest{};
        for (;;) {
            LONG total = pad;
            widest = 0;
            for (int i = 0; i < count; ++i) {
                const auto& crop = cards[i].crop;
                const double aspect = double(crop.right - crop.left) / (crop.bottom - crop.top);
                widths[i] = std::lround(imageH * std::clamp(aspect, 1., 2.)) + 2 * pad;
                widest = std::max(widest, widths[i]);
                total += widths[i] + pad;
            }
            if (side || total <= spanX || imageH <= minH) break;
            imageH = std::max(minH, imageH - std::max(1, pad / 2));
        }
        const LONG height = imageH + 2 * pad + label;
        LONG cursor = pad;
        for (int i = 0; i < count; ++i) {
            const auto cap = (spanX - pad) / (side ? 1 : count) - pad;
            const LONG width = std::min(side ? widest : widths[i], cap);
            const LONG x = side ? pad : cursor, y = side ? cursor : pad;
            cards[i].box = {x, y, x + width, y + height};
            cursor += (side ? height : width) + pad;
            if (!fit(i)) return false;
        }
        const auto w = cards[count - 1].box.right + pad, h = cards[count - 1].box.bottom + pad;
        const auto origin = lume_dock::DockPopupOrigin(space, tile, direction, w, h);
        area = {origin.x, origin.y, origin.x + w, origin.y + h};
        font = CreateFontW(-std::lround(13 * dpi), 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
        auto region = CreateRoundRectRgn(0, 0, w + 1, h + 1, 4 * pad, 4 * pad);
        if (region && !SetWindowRgn(popup, region, FALSE)) DeleteObject(region);
        entering = !reduced && !theme::colors().contrast;
        return (!entering || fade(80)) && show();
    }

    bool prepare(const IconSource& source)
    {
        cards[0].source = source;
        count = 1;
        if (!GetWindowRect(source.hwnd, &from) || IsRectEmpty(&from) ||
            MonitorFromWindow(source.hwnd, MONITOR_DEFAULTTONULL) != MonitorFromRect(&tile, MONITOR_DEFAULTTONEAREST) ||
            !UnionRect(&area, &from, &tile) || area.right - area.left > 16384 || area.bottom - area.top > 16384)
            return false;
        if (FAILED(DwmRegisterThumbnail(popup, source.hwnd, &thumbs.front()))) return false;
        SIZE size{};
        if (FAILED(DwmQueryThumbnailSourceSize(thumbs.front(), &size)) ||
            size.cx < 12 || size.cy < 12) return false;
        const RECT sourceBox{0, 0, size.cx, size.cy};
        slices = std::min(genie::sliceCount(from, edge), genie::sliceCount(sourceBox, edge));
        if (slices < 12) return false;
        for (int i = 1; i < slices; ++i)
            if (FAILED(DwmRegisterThumbnail(popup, source.hwnd, &thumbs[i]))) return false;
        crops = genie::strips(sourceBox, tile, edge, 0, slices);
        OffsetRect(&from, -area.left, -area.top);
        OffsetRect(&tile, -area.left, -area.top);
        return render(0) && show();
    }

    bool render(float progress)
    {
        if (progress >= 1) return false;
        const auto strips = genie::strips(from, tile, edge, progress, slices);
        bool changed = false;
        for (int i = 0; i < slices; ++i) {
            const auto& r = strips[i];
            if (rendered && EqualRect(&previous[i], &r)) continue;
            // The crop is immutable for the lifetime of the relationship.
            if (!update(thumbs[i], r, rendered ? nullptr : &crops[i])) return false;
            changed = true;
        }
        if (changed) {
            auto mask = genie::silhouette(strips, edge);
            if (!mask) return false;
            if (!SetWindowRgn(popup, mask, FALSE)) { DeleteObject(mask); return false; }
            previous = strips;
            rendered = true;
        }
        // Dissolve the last short tail instead of snapping the final strips off.
        return fade(BYTE(std::lround(255 * (1 - smooth((progress - .78f) / .19f)))));
    }

    bool visible() const
    {
        return popup && IsWindowVisible(input) && !IsIconic(input) && IsWindowVisible(popup);
    }

    bool selectionPending(double now) const
    {
        return chosen >= 0 && now < selectionUntil;
    }

    bool advance()
    {
        if (!visible()) return false;
        const double now = AnimationSeconds();
        // An already queued frame or watchdog may run before the posted click.
        // Keep that single selection briefly, still validating every surface.
        if (dismissed && !selectionPending(now)) return false;
        if (flight || dismissed || !lastCheck || now - lastCheck >= .064) {
            lastCheck = now;
            if (!excluded(popup)) return false;
            for (int i = 0; i < count; ++i)
                if (!usable(input, cards[i].source)) return false;
        }
        if (dismissed) return true;
        if (flight) {
            // An app can veto SC_MINIMIZE or restore itself. Never hold a
            // cover over it indefinitely or issue the command a second time.
            if (!IsIconic(cards[0].source.hwnd)) return !flyingSince && now - start < .180;
            if (now - start >= .65 || theme::colors().contrast) return false;
            if (!flyingSince) flyingSince = now;
            // A fallback timer can coincide with the display's frame message.
            // Always measure from the original QPC timestamp, never count ticks.
            if (now - lastRender < .002) return true;
            lastRender = now;
            return render(float((now - flyingSince) / genie::flightSeconds));
        }
        if (entering) {
            const auto t = theme::colors().contrast ? 1.f : float((now - start) / .115);
            if (!fade(BYTE(std::lround(80 + 175 * smooth(t))))) return false;
            entering = t < 1;
        }
        // DWM supplies live pixels. Resize or title changes need a sparse
        // metadata refresh only, independent of display refresh rate.
        if (now - lastRefresh >= .5) {
            lastRefresh = now;
            for (int i = 0; i < count; ++i) {
                auto& card = cards[i];
                SIZE size{};
                if (FAILED(DwmQueryThumbnailSourceSize(thumbs[i], &size)) || size.cx <= 0 || size.cy <= 0)
                    return false;
                const auto crop = visibleCrop(card.source.hwnd, size);
                if (!EqualRect(&card.crop, &crop)) {
                    card.crop = crop;
                    if (!fit(i)) return false;
                }
                if (card.source.pid == GetCurrentProcessId()) continue;
                wchar_t title[128]{};
                GetWindowTextW(card.source.hwnd, title, ARRAYSIZE(title));
                if (lstrcmpW(card.title, title) != 0) {
                    wcscpy_s(card.title, title);
                    InvalidateRect(popup, &card.box, FALSE);
                }
            }
        }
        POINT p{};
        if (now - start >= 30 || !GetCursorPos(&p)) return false;
        if (PtInRect(&tile, p) || PtInRect(&area, p)) leftAt = 0;
        else if (!leftAt) leftAt = now;
        else if (now - leftAt > .28) return false;
        hover(hit({p.x - area.left, p.y - area.top}));
        return true;
    }

    void hover(int index)
    {
        if (hot == index) return;
        if (hot >= 0) InvalidateRect(popup, &cards[hot].box, FALSE);
        hot = index;
        if (hot >= 0) InvalidateRect(popup, &cards[hot].box, FALSE);
    }

    int hit(POINT p) const
    {
        for (int i = 0; i < count; ++i) if (PtInRect(&cards[i].box, p)) return i;
        return -1;
    }

    void paint(HDC dc) const
    {
        const auto& c = theme::colors();
        const auto saved = SaveDC(dc);
        RECT bounds{};
        GetClientRect(popup, &bounds);
        const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
        SetDCBrushColor(dc, c.panel);
        FillRect(dc, &bounds, brush);
        SetBkMode(dc, TRANSPARENT);
        if (font) SelectObject(dc, font);
        if (!c.contrast && bounds.right > 1 && bounds.bottom > 1) {
            using namespace visuals;
            Graphics g(dc);
            g.SetPageUnit(UnitPixel);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            const RectF surface(.5f, .5f, float(bounds.right - 1), float(bounds.bottom - 1));
            box(g, surface, 2.f * pad, visuals::brush(c.card), visuals::brush(c.panel));
            visuals::edge(g, surface, 2.f * pad, visuals::brush(c.outline), 1.f);
            for (int i = 0; i < count; ++i) {
                const auto& r = cards[i].box;
                const RectF card(float(r.left), float(r.top), float(r.right - r.left), float(r.bottom - r.top));
                const auto tint = i == pressed ? c.press : i == hot ? c.selection : c.card;
                box(g, card, pad * 1.45f, visuals::brush(tint), visuals::brush(tint, 188));
                visuals::edge(g, card, pad * 1.45f, visuals::brush(i == hot ? c.accent : c.divider),
                              i == hot ? std::max(1.f, pad * .18f) : 1.f);
            }
        }
        for (int i = 0; i < count; ++i) {
            const auto& card = cards[i];
            if (c.contrast) {
                SetDCBrushColor(dc, i == hot ? GetSysColor(COLOR_HIGHLIGHT) : c.card);
                FillRect(dc, &card.box, brush);
            }
            SetTextColor(dc, i != hot ? c.text : c.contrast ? GetSysColor(COLOR_HIGHLIGHTTEXT) : c.accent);
            RECT text{card.box.left + pad, card.box.bottom - label - pad, card.box.right - pad, card.box.bottom - pad};
            DrawTextW(dc, card.title[0] ? card.title : L"窗口", -1, &text,
                      DT_NOPREFIX | DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        }
        RestoreDC(dc, saved);
    }

    static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
    {
        auto* s = reinterpret_cast<State*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!s) return DefWindowProcW(hwnd, msg, w, l);
        if (msg == WM_NCDESTROY) s->popup = nullptr;
        if (msg == WM_CLOSE) { s->chosen = -1; s->dismissed = true; return 0; }
        if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
        if (msg == WM_NCHITTEST && s->flight) return HTTRANSPARENT;
        if (msg == WM_ERASEBKGND) return TRUE;
        if (msg == WM_PAINT) {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            if (!s->flight && !IsRectEmpty(&ps.rcPaint)) {
                HDC buffer{};
                const auto paint = BeginBufferedPaint(dc, &ps.rcPaint, BPBF_COMPATIBLEBITMAP, nullptr, &buffer);
                s->paint(paint ? buffer : dc);
                if (paint) EndBufferedPaint(paint, TRUE);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        if (!s->flight && msg == WM_MOUSEMOVE) {
            if (!s->tracking) {
                TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
                s->tracking = TrackMouseEvent(&track) != FALSE;
            }
            s->hover(s->hit({GET_X_LPARAM(l), GET_Y_LPARAM(l)}));
            return 0;
        }
        if (!s->flight && (msg == WM_CANCELMODE || msg == WM_MOUSELEAVE || msg == WM_CAPTURECHANGED)) {
            s->tracking = false;
            s->pressed = -1;
            s->hover(-1);
            return 0;
        }
        if (!s->flight && !s->dismissed && (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP)) {
            const int i = s->hit({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
            s->hover(i);
            if (i >= 0) InvalidateRect(hwnd, &s->cards[i].box, FALSE);
            if (msg == WM_LBUTTONDOWN) s->pressed = i;
            else {
                if (i >= 0 && i == s->pressed && usable(s->input, s->cards[i].source)) {
                    s->dismissed = true;
                    s->entering = false;
                    if (PostMessageW(s->input, selected, WPARAM(s->cards[i].source.token), 0)) {
                        s->chosen = i;
                        s->selectionUntil = AnimationSeconds() + .250;
                    }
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
bool WindowEffects::animating() const { return state && (state->flight || state->entering); }
bool WindowEffects::previewing() const { return state && !state->flight; }

bool WindowEffects::consumeSelection(WPARAM token)
{
    // A posted message alone is not authority to activate a window. Consume
    // only the click still attached to this exact thumbnail and Catalog ID.
    if (!state || !state->selectionPending(AnimationSeconds()) ||
        !state->visible() || !excluded(state->popup)) return false;
    const auto& source = state->cards[state->chosen].source;
    if (source.token != token || !usable(state->input, source)) return false;
    close();
    return true;
}

bool WindowEffects::preview(HWND input, const std::vector<IconSource>& sources, RECT tile, unsigned edge,
                            float dpi, bool reduced)
{
    close();
    if (sources.empty() || !IsWindowVisible(input) || IsRectEmpty(&tile) ||
        !std::isfinite(dpi) || dpi <= 0 || dpi > 8) return false;
    auto next = std::make_unique<State>();
    if (!next->create(input, tile, edge, false) || !next->previews(sources, dpi, reduced)) return false;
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
