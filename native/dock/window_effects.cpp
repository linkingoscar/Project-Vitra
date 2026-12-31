// Adapted from Atrium Desktop 8fda9ca3, native/core/render/genie_mesh.h
// (ComputeGenieRows, GenieTimingForSpeed) and native/core/ui/window_preview.cpp (thumbnail
// registration, sizing and lifetime). MIT, see third-party/atrium-dock/LICENSE.
// Copyright (c) 2026 wynter-yaxley and Atrium Desktop contributors.
#include "window_effects.h"
#include "desktop_prompt.h"
#include "windows/flight.h"
#include "windows/preview.h"
#include "preview_snapshot.h"
#include "layout.h"
#include "visuals.h"
#include "lume_dock_spring.h"

#include <dwmapi.h>
#include <uxtheme.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <utility>
#include <unordered_set>
#include <wrl/client.h>
#include <initguid.h>
#include <oleacc.h>

namespace vitra::dock {
namespace {
using lume::platform::windows::AnimationSeconds;

bool clientAnimations()
{
    BOOL enabled{};
    return SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) && enabled;
}

float smooth(float t)
{
    t = std::clamp(t, 0.f, 1.f);
    return t * t * (3 - 2 * t);
}

bool currentWindow(HWND input, const IconSource& source)
{
    const auto h = source.hwnd;
    DWORD pid{};
    return h && h != input && source.pid && source.token && GetWindowThreadProcessId(h, &pid) &&
           pid == source.pid && GetAncestor(h, GA_ROOT) == h && IsWindowVisible(h);
}

// Only Catalog may switch to a dialog. Track the enabled owned popup to
// reject changed or disabled targets between posting and consumption.
HWND receiver(const IconSource& source)
{
    const auto owner = source.hwnd;
    if (IsWindowEnabled(owner)) return owner;
    for (const auto child : {GetWindow(owner, GW_ENABLEDPOPUP), GetLastActivePopup(owner)}) {
        DWORD pid{}, cloaked{};
        if (child && child != owner && GetWindowThreadProcessId(child, &pid) && pid == source.pid &&
            GetAncestor(child, GA_ROOTOWNER) == owner && IsWindowVisible(child) && IsWindowEnabled(child) &&
            SUCCEEDED(DwmGetWindowAttribute(child, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && !cloaked)
            return child;
    }
    return nullptr;
}

bool usable(HWND input, const IconSource& source)
{
    const auto h = source.hwnd;
    DWORD affinity{}, cloaked{};
    return currentWindow(input, source) && (!GetWindowDisplayAffinity(h, &affinity) || affinity == WDA_NONE) &&
           SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && !cloaked;
}

bool excluded(HWND hwnd)
{
    DWORD mode{};
    return hwnd && GetWindowDisplayAffinity(hwnd, &mode) && mode == WDA_EXCLUDEFROMCAPTURE;
}

RECT restorePlacement(HWND hwnd, HMONITOR display)
{
    MONITORINFO screen{sizeof(screen)};
    WINDOWPLACEMENT placement{sizeof(placement)};
    if (!display || !IsIconic(hwnd) || !IsWindowEnabled(hwnd) ||
        !GetMonitorInfoW(display, &screen) || !GetWindowPlacement(hwnd, &placement)) return {};
    SetLastError(ERROR_SUCCESS);
    const auto style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (!style && GetLastError() != ERROR_SUCCESS) return {};
    const auto box = genie::restoreBounds(placement, (style & WS_EX_TOOLWINDOW) != 0, screen);
    return !IsRectEmpty(&box) && MonitorFromRect(&box, MONITOR_DEFAULTTONULL) == display ? box : RECT{};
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
    }
    // Even initially hidden restore strips need their own immutable source
    // rectangle before the first non-empty frame.
    if (crop) {
        p.dwFlags |= DWM_TNP_RECTSOURCE | DWM_TNP_OPACITY | DWM_TNP_SOURCECLIENTAREAONLY;
        p.rcSource = *crop;
        p.opacity = 255;
    }
    return SUCCEEDED(DwmUpdateThumbnailProperties(thumb, &p));
}
}

// Keep the full Atrium row count for large sources. A small window should
// neither pay for 48 thumbnails nor split a pixel between multiple rows.
int genie::sliceCount(RECT source, unsigned edge)
{
    if (!bounded(source) || edge > 3) return 0;
    const int span = layout::vertical(edge) ? source.right - source.left : source.bottom - source.top;
    return std::min(span, std::clamp(1 + (span - 1) / 36, 12, rows));
}

// Atrium's bend and delayed leading edge, reduced to bounded DWM strips.
// Transform only geometry so the window content stays upright on all edges.
genie::Strips genie::strips(RECT window, RECT tile, unsigned edge, float progress, int slices)
{
    Strips result{};
    RECT extent{};
    if (edge > 3 || IsRectEmpty(&window) || IsRectEmpty(&tile) || !UnionRect(&extent, &window, &tile) ||
        !bounded(extent) || !std::isfinite(progress) || progress >= 1 ||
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
    struct Item {
        IconSource source{};
        std::wstring caption;
    };
    struct Card {
        IconSource source{};
        RECT box{}, picture{}, crop{};
        std::wstring title;
        bool unavailable{};
        HWND recipient{};
    };
    HWND input{}, popup{};
    RECT tile{}, area{}, from{}, anchor{}, destination{};
    HMONITOR display{};
    genie::Flight motion;
    bool landed{}, shown{};
    unsigned edge{};
    bool flight{}, dismissed{}, entering{}, tracking{}, rendered{};
    bool keyboard{};
    Microsoft::WRL::ComPtr<IAccPropServices> accessibility;
    int count{}, slices{}, hot{-1}, pressed{-1}, pad{}, label{};
    static constexpr int back = -2, next = -3;
    std::vector<Item> items;
    LPARAM session{};
    preview::Layout page;
    preview::Cursor cursor;
    preview::Selection selection;
    HFONT font{};
    double start{}, leftAt{}, lastCheck{}, lastRefresh{};
    BYTE opacity{255};
    std::array<Card, preview::capacity> cards{};
    std::array<HTHUMBNAIL, genie::rows> thumbs{};
    genie::Strips crops{}, previous{};

    void release(int i)
    {
        if (thumbs[i]) DwmUnregisterThumbnail(std::exchange(thumbs[i], nullptr));
    }

    void clearThumbs()
    {
        for (int i = 0; i < (flight ? genie::rows : preview::capacity); ++i) release(i);
    }

    ~State()
    {
        if (popup) ShowWindow(popup, SW_HIDE);
        clearThumbs();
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
        if (!flight)
            CoCreateInstance(CLSID_AccPropServices, nullptr, CLSCTX_INPROC_SERVER,
                             IID_PPV_ARGS(accessibility.GetAddressOf()));
        return SetWindowDisplayAffinity(popup, WDA_EXCLUDEFROMCAPTURE) && excluded(popup);
    }

    bool show()
    {
        start = lastRefresh = AnimationSeconds();
        shown = excluded(popup) && IsWindowVisible(input) &&
                SetWindowPos(popup, HWND_TOPMOST, area.left, area.top, area.right - area.left,
                             area.bottom - area.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        return shown && !dismissed;
    }

    bool fade(BYTE value)
    {
        if (value == opacity) return true;
        if (!SetLayeredWindowAttributes(popup, 0, value, LWA_ALPHA)) return false;
        opacity = value;
        return true;
    }

    void refresh(int i, bool initial)
    {
        auto& card = cards[i];
        const auto& source = card.source;
        // Avoid synchronous WM_GETTEXT callbacks into our own UI. Catalog
        // captions also cover title-only entries and transient empty strings.
        if (source.pid != GetCurrentProcessId()) {
            wchar_t title[256]{};
            if (GetWindowTextW(source.hwnd, title, ARRAYSIZE(title)) && card.title != title) {
                card.title = title;
                if (!initial && hot == i) announcePosition();
                InvalidateRect(popup, &card.box, FALSE);
            }
        }
        if (!thumbs[i]) return;
        SIZE size{};
        if (SUCCEEDED(DwmQueryThumbnailSourceSize(thumbs[i], &size)) && size.cx > 0 && size.cy > 0) {
            const RECT crop = visibleCrop(source.hwnd, size);
            if (!initial && EqualRect(&card.crop, &crop)) return;
            card.crop = crop;
            if (update(thumbs[i], preview::fitBox(card.picture, crop), &crop)) return;
        }
        release(i);
        if (!initial && hot == i) announcePosition();
        InvalidateRect(popup, &card.box, FALSE);
    }

    const wchar_t* status(int i) const
    {
        const auto& card = cards[i];
        if (card.unavailable) return L"窗口不可用";
        if (!card.recipient) return L"暂不可切换";
        if (card.recipient != card.source.hwnd) return L"有对话框";
        return thumbs[i] ? L"实时预览" : L"仅标题";
    }

    void announcePosition() const
    {
        // Keep captions out of the top-level title. The client annotation
        // exists only on the live popup and follows its virtual focus.
        wchar_t name[96]{};
        swprintf_s(name, L"琉境 · 窗口预览 · 第 %zu/%zu 页 · %ls · %zu/%zu%ls",
                   cursor.first() / page.slots + 1, (cursor.total - 1) / page.slots + 1,
                   status(hot), cursor.index + 1, cursor.total,
                   cursor.reselect ? L" · 窗口已变化，请重新选择" : L"");
        SetWindowTextW(popup, name);
        if (accessibility) {
            const auto accessibleName = cards[hot].title + L" · " + name;
            if (FAILED(accessibility->SetHwndPropStr(popup, DWORD(OBJID_CLIENT), CHILDID_SELF,
                                                     PROPID_ACC_NAME, accessibleName.c_str())))
                clearAnnouncement();
        }
        NotifyWinEvent(EVENT_OBJECT_NAMECHANGE, popup, OBJID_CLIENT, CHILDID_SELF);
    }

    void clearAnnouncement() const
    {
        if (accessibility)
            accessibility->ClearHwndProps(popup, DWORD(OBJID_CLIENT), CHILDID_SELF, &PROPID_ACC_NAME, 1);
    }

    void bindPage()
    {
        // Seelen's visible set is scoped to a page. A release from the prior
        // page must never complete a press on this one, even at the same x/y.
        pressed = -1;
        clearThumbs();
        count = cursor.count();
        hot = cursor.focused();
        preview::Visible visible;
        for (int i = 0; i < count; ++i) {
            const auto& item = items[cursor.first() + i];
            auto& card = cards[i];
            card = {};
            card.source = item.source;
            card.title = item.caption.empty() ? L"窗口" : item.caption;
            card.box = page.card(i, count);
            const auto& box = card.box;
            const RECT clip{box.left + pad, box.top + pad, box.right - pad, box.bottom - label - pad};
            const auto& source = card.source;
            card.unavailable = !currentWindow(input, source);
            if (card.unavailable) continue;
            card.recipient = receiver(source);
            if (usable(input, source)) {
                card.picture = visible.take(source.hwnd, box, page.viewport, clip);
                if (!IsRectEmpty(&card.picture) && FAILED(DwmRegisterThumbnail(popup, source.hwnd, &thumbs[i])))
                    thumbs[i] = nullptr;
            }
            refresh(i, true);
        }
        announcePosition();
        InvalidateRect(popup, nullptr, FALSE);
    }

    bool previews(float dpi, bool reduced, size_t focus = 0)
    {
        MONITORINFO info{sizeof(info)};
        RECT panel{};
        if (items.empty() || !GetWindowRect(input, &panel) ||
            !GetMonitorInfoW(MonitorFromRect(&tile, MONITOR_DEFAULTTONEAREST), &info)) return false;
        page = preview::arrange(info.rcWork, panel, tile, layout::popupEdge(edge), dpi, items.size());
        if (!page.slots) return false;
        pad = page.pad;
        label = page.label;
        area = page.area;
        cursor.total = items.size();
        cursor.slots = page.slots;
        cursor.index = std::min(focus, cursor.total - 1);
        bindPage();
        const LONG w = area.right - area.left, h = area.bottom - area.top;
        font = CreateFontW(-std::lround(13 * dpi), 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
        auto region = CreateRoundRectRgn(0, 0, w + 1, h + 1, 4 * pad, 4 * pad);
        if (region && !SetWindowRgn(popup, region, FALSE)) DeleteObject(region);
        entering = !reduced && !theme::colors().contrast;
        return (!entering || fade(80)) && show();
    }

    bool prepare(const IconSource& source, bool restoring = false)
    {
        cards[0].source = source;
        count = 1;
        anchor = tile;
        display = MonitorFromRect(&anchor, MONITOR_DEFAULTTONULL);
        if (restoring) {
            destination = restorePlacement(source.hwnd, display);
            from = destination;
        } else if (!GetWindowRect(source.hwnd, &from)) return false;
        if (IsRectEmpty(&from) || !sameDisplay() ||
            !UnionRect(&area, &from, &tile) || !genie::bounded(area))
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
        crops = genie::strips(sourceBox, sourceBox, edge, 0, slices);
        OffsetRect(&from, -area.left, -area.top);
        OffsetRect(&tile, -area.left, -area.top);
        return render(restoring ? 1.f : 0.f) && show();
    }

    bool render(float progress)
    {
        if (progress > 1) return false;
        const auto strips = genie::strips(from, tile, edge, progress, slices);
        bool changed = false;
        for (int i = 0; i < slices; ++i) {
            const auto& r = strips[i];
            if (rendered && EqualRect(&previous[i], &r)) continue;
            // The crop is immutable for the lifetime of the relationship.
            if (!update(thumbs[i], r, rendered ? nullptr : &crops[i])) return false;
            changed = true;
        }
        // The first frame of an independent restore has no pixels. Keep the
        // whole layered popup invisible until a real silhouette is available.
        if (std::all_of(strips.begin(), strips.end(), [](const RECT& r) { return IsRectEmpty(&r); })) {
            previous = strips;
            rendered = true;
            return fade(0);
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

    bool select(int index)
    {
        if (dismissed || !visible() || !excluded(popup) || index < 0 || index >= count) return false;
        const auto& card = cards[index];
        if (card.unavailable || !currentWindow(input, card.source) || !card.recipient ||
            receiver(card.source) != card.recipient) return false;
        dismissed = true;
        entering = false;
        const auto token = WPARAM(card.source.token);
        if (!PostMessageW(input, selected, token, session)) return false;
        selection = {token, session, AnimationSeconds() + .250};
        return true;
    }

    bool key(WPARAM value, bool fromKeyboard)
    {
        const bool choose = value == VK_RETURN || value == VK_SPACE;
        const auto first = cursor.first();
        if (!choose && !cursor.move(value)) return false;
        keyboard = fromKeyboard;
        pressed = -1;
        leftAt = 0;
        if (choose) {
            if (!cursor.reselect) select(hot);
        } else {
            if (cursor.first() != first) bindPage();
            else hover(cursor.focused());
        }
        return true;
    }

    bool sameDisplay() const
    {
        return display && display == MonitorFromRect(&anchor, MONITOR_DEFAULTTONULL) &&
               display == MonitorFromWindow(input, MONITOR_DEFAULTTONULL) &&
               display == MonitorFromWindow(cards[0].source.hwnd, MONITOR_DEFAULTTONULL);
    }

    bool samePlacement() const
    {
        if (IsRectEmpty(&destination)) return true;
        const auto now = restorePlacement(cards[0].source.hwnd, display);
        return EqualRect(&now, &destination);
    }

    bool advance(double now)
    {
        if (!visible()) return false;
        // A watchdog may run before the posted click. Keep it briefly and
        // revalidate the identity, even if the source has no live image.
        if (dismissed && (!selection.pending(now) || !currentWindow(input, cards[hot].source) ||
            receiver(cards[hot].source) != cards[hot].recipient)) return false;
        if (flight || dismissed || !lastCheck || now - lastCheck >= .064) {
            lastCheck = now;
            if (!excluded(popup)) return false;
            if (flight) {
                if (!usable(input, cards[0].source) || !sameDisplay() || !samePlacement() ||
                    theme::colors().contrast) return false;
            } else {
                for (int i = 0; i < count; ++i) {
                    auto& card = cards[i];
                    if (card.unavailable) continue;
                    card.unavailable = !currentWindow(input, card.source);
                    const auto target = card.unavailable ? nullptr : receiver(card.source);
                    const bool drop = thumbs[i] && (card.unavailable || !usable(input, card.source));
                    if (!drop && !card.unavailable && target == card.recipient) continue;
                    card.recipient = target;
                    if (drop) release(i);
                    if (i == hot) announcePosition();
                    InvalidateRect(popup, &card.box, FALSE);
                }
            }
        }
        if (dismissed) return true;
        if (flight) {
            // Check cancellation even on coincident watchdog and frame ticks.
            switch (motion.advance(now, IsIconic(cards[0].source.hwnd) != FALSE)) {
            case genie::Step::wait: return true;
            case genie::Step::stop: return false;
            case genie::Step::landed: landed = true; return false;
            case genie::Step::draw: break;
            }
            return render(motion.position());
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
            for (int i = 0; i < count; ++i)
                if (!cards[i].unavailable) refresh(i, false);
        }
        if (keyboard) return true;
        POINT p{};
        if (now - start >= 30 || !GetCursorPos(&p)) return false;
        if (PtInRect(&tile, p) || PtInRect(&area, p)) leftAt = 0;
        else if (!leftAt) leftAt = now;
        else if (now - leftAt > .28) return false;
        return true;
    }

    void hover(int index)
    {
        if (index < 0 || hot == index) return;
        cursor.index = cursor.first() + index;
        hot = index;
        announcePosition();
        InvalidateRect(popup, nullptr, FALSE);
    }

    int hit(POINT p) const
    {
        if (cursor.before() && PtInRect(&page.back, p)) return back;
        if (cursor.after() && PtInRect(&page.next, p)) return next;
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
            if (!thumbs[i]) {
                RECT hint{text.left, card.box.top + pad, text.right, text.top};
                DrawTextW(dc, status(i), -1, &hint,
                          DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
            }
            const bool warn = cursor.reselect && hot == i && page.slots == cursor.total;
            const auto prefix = warn ? L"请重选" : thumbs[i] && card.recipient != card.source.hwnd ? status(i) : L"";
            DrawTextW(dc, *prefix ? (std::wstring(prefix) + L" · " + card.title).c_str() : card.title.c_str(), -1, &text,
                      DT_NOPREFIX | DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
            if (hot == i) {
                RECT ring = card.box;
                InflateRect(&ring, -2, -2);
                DrawFocusRect(dc, &ring);
            }
        }
        if (page.slots < cursor.total) {
            const auto caption = [&](RECT r, const wchar_t* value, bool enabled) {
                SetTextColor(dc, enabled ? c.text : c.muted);
                DrawTextW(dc, value, -1, &r, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
            };
            wchar_t counter[96]{};
            if (page.counter.right - page.counter.left >= 7 * label)
                swprintf_s(counter, L"第 %zu / %zu 个窗口    第 %zu / %zu 页", cursor.index + 1,
                           cursor.total, cursor.first() / page.slots + 1, (cursor.total - 1) / page.slots + 1);
            else swprintf_s(counter, L"%zu/%zu", cursor.index + 1, cursor.total);
            caption(page.back, L"◀", cursor.before());
            caption(page.counter, cursor.reselect ? L"窗口已变化，请重新选择" : counter, true);
            caption(page.next, L"▶", cursor.after());
        }
        RestoreDC(dc, saved);
    }

    static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
    {
        auto* s = reinterpret_cast<State*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!s) return DefWindowProcW(hwnd, msg, w, l);
        if (msg == WM_DESTROY) s->clearAnnouncement();
        if (msg == WM_NCDESTROY) s->popup = nullptr;
        // The initial move from (0,0) to a scaled secondary monitor can
        // change DPI before the popup has even been shown.
        if (msg == WM_CLOSE || msg == WM_DISPLAYCHANGE || (msg == WM_DPICHANGED && s->shown) ||
            (s->flight && msg == WM_SETTINGCHANGE && w == SPI_SETCLIENTAREAANIMATION)) {
            s->selection = {};
            s->dismissed = true;
            ShowWindow(hwnd, SW_HIDE);
            s->clearThumbs();
            return 0;
        }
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
        if (!s->flight && !s->dismissed && msg == WM_MOUSEMOVE) {
            // Refreshing a popup under the stationary pointer can synthesize a move.
            if (s->cursor.reselect) return 0;
            if (!s->tracking) {
                TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
                s->tracking = TrackMouseEvent(&track) != FALSE;
            }
            s->keyboard = false;
            s->hover(s->hit({GET_X_LPARAM(l), GET_Y_LPARAM(l)}));
            return 0;
        }
        if (!s->flight && (msg == WM_CANCELMODE || msg == WM_MOUSELEAVE || msg == WM_CAPTURECHANGED)) {
            s->tracking = false;
            s->pressed = -1;
            if (msg == WM_CANCELMODE) s->selection = {};
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (!s->flight && !s->dismissed && msg == WM_MOUSEWHEEL) {
            s->key(GET_WHEEL_DELTA_WPARAM(w) > 0 ? VK_PRIOR : VK_NEXT, false);
            return 0;
        }
        if (!s->flight && !s->dismissed && (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP)) {
            const int i = s->hit({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
            s->keyboard = false;
            if (!s->cursor.reselect) s->hover(i);
            if (i >= 0) InvalidateRect(hwnd, &s->cards[i].box, FALSE);
            if (msg == WM_LBUTTONDOWN) s->pressed = i;
            else {
                if (i == s->pressed) {
                    if (i == back || i == next) s->key(i == back ? VK_PRIOR : VK_NEXT, false);
                    else if (i >= 0) {
                        s->hover(i);
                        s->select(i);
                    }
                }
                s->pressed = -1;
            }
            return 0;
        }
        return DefWindowProcW(hwnd, msg, w, l);
    }
};

WindowEffects::WindowEffects() : WindowEffects(AnimationSeconds, clientAnimations) {}
WindowEffects::WindowEffects(double (*clock)(), bool (*enabled)())
    : motionTime(clock ? clock : AnimationSeconds), motionEnabled(enabled ? enabled : clientAnimations) {}
WindowEffects::~WindowEffects() = default;
void WindowEffects::close() { state.reset(); }
bool WindowEffects::animating() const { return state && (state->flight || state->entering); }
bool WindowEffects::previewing() const { return state && !state->flight; }

size_t WindowEffects::livePreviews() const
{
    if (!previewing()) return 0;
    return std::count_if(state->thumbs.begin(), state->thumbs.begin() + state->count,
                         [](HTHUMBNAIL h) { return h != nullptr; });
}

bool WindowEffects::consumeSelection(WPARAM token)
{
    return consumeSelection(token, 0);
}

bool WindowEffects::consumeSelection(WPARAM token, LPARAM session)
{
    if (!previewing()) return false;
    const auto& source = state->cards[state->hot].source;
    if (source.token != token || !state->selection.consume(token, session, AnimationSeconds())) return false;
    // Consume the matching request even on denial. Restoring visibility
    // or permission must not arm that request again.
    const bool valid = state->visible() && excluded(state->popup) && currentWindow(state->input, source) &&
                       receiver(source) == state->cards[state->hot].recipient;
    close();
    return valid;
}

bool WindowEffects::previewKey(WPARAM key)
{
    if (!previewing()) return false;
    if (key == VK_ESCAPE) {
        close();
        return true;
    }
    if (state->dismissed) return key == VK_RETURN || key == VK_SPACE;
    return state->key(key, true);
}

bool WindowEffects::preview(HWND input, const std::vector<IconSource>& sources, RECT tile, unsigned edge,
                            float dpi, bool reduced)
{
    close();
    if (sources.empty() || !IsWindowVisible(input) || IsRectEmpty(&tile) ||
        !std::isfinite(dpi) || dpi <= 0 || dpi > 8) return false;
    auto next = std::make_unique<State>();
    std::unordered_set<HWND> seen;
    for (const auto& source : sources) {
        if (currentWindow(input, source) && seen.insert(source.hwnd).second)
            next->items.push_back({source, {}});
    }
    if (next->items.empty() || !next->create(input, tile, edge, false) || !next->previews(dpi, reduced))
        return false;
    state = std::move(next);
    return true;
}

bool WindowEffects::preview(HWND input, const PreviewSnapshot& snapshot, RECT tile, unsigned edge,
                            float dpi, bool reduced)
{
    if (snapshot.session <= lastSession) return false;
    lastSession = snapshot.session;
    auto next = std::make_unique<State>();
    IconSource prior{};
    bool needsMove{};
    size_t focus{};
    if (previewing() && state->input == input && state->session &&
        state->cards[state->hot].source.app == snapshot.app) {
        prior = state->cards[state->hot].source;
        focus = state->cursor.index;
        needsMove = state->cursor.reselect || state->dismissed;
        next->keyboard = state->keyboard;
    }
    close();
    if (!snapshot.app || snapshot.targets.empty() || !IsWindowVisible(input) || IsRectEmpty(&tile) ||
        !std::isfinite(dpi) || dpi <= 0 || dpi > 8 || edge > 3) return false;
    next->session = LPARAM(snapshot.session);
    next->items.reserve(snapshot.targets.size());
    next->cursor.reselect = prior.token != 0;
    uint64_t previous{};
    for (const auto& target : snapshot.targets) {
        const auto& window = target.window;
        // I supplies the native snapshot in strictly increasing token order.
        if (window.app != snapshot.app || window.token <= previous) return false;
        previous = window.token;
        const auto& src = target.source;
        if (src && (src->app != window.app || src->token != window.token)) return false;
        if (window.token == prior.token && src && src->hwnd == prior.hwnd && src->pid == prior.pid) {
            focus = next->items.size();
            next->cursor.reselect = needsMove;
        }
        next->items.push_back({{window.app, window.token, src ? src->hwnd : nullptr, src ? src->pid : 0},
                               window.title.empty() ? window.label : window.title});
    }
    if (!next->create(input, tile, edge, false) || !next->previews(dpi, reduced, focus)) return false;
    state = std::move(next);
    return true;
}

bool WindowEffects::canAnimate(HWND input, RECT tile, unsigned edge, float dpi) const
{
    return dpi > 0 && dpi <= 8 && edge <= 3 && genie::bounded(tile) && !theme::colors().contrast &&
           (motionEnabled() || scriptedDockMotion(input));
}

bool WindowEffects::beginRestore(HWND input, IconSource source, RECT tile, unsigned edge, float dpi)
{
    close();
    const auto eligible = [&] {
        return source.app && IsWindowVisible(input) && !IsIconic(input) && usable(input, source) &&
               IsIconic(source.hwnd) && IsWindowEnabled(source.hwnd);
    };
    if (!eligible() || !canAnimate(input, tile, edge, dpi)) return false;
    auto next = std::make_unique<State>();
    if (!next->create(input, tile, edge, true) || !next->prepare(source, true) ||
        !eligible() || !next->visible() || !excluded(next->popup) ||
        !next->sameDisplay() || !next->samePlacement()) return false;
    const double now = motionTime();
    if (!std::isfinite(now)) return false;
    next->motion.beginRestore(now);
    ++flightSerial;
    state = std::move(next);
    return true;
}

bool WindowEffects::minimize(HWND input, IconSource source, RECT tile, unsigned edge, float dpi)
{
    // A repeated click while SC_MINIMIZE is still queued must not post it twice.
    if (flightSession() && input == state->input && genie::sameTarget(state->cards[0].source, source) &&
        state->visible() && currentWindow(input, source) && !IsIconic(source.hwnd) && state->motion.awaitingMinimize())
        return true;
    close();
    const auto valid = [&] {
        return IsWindowVisible(input) && usable(input, source) && !IsIconic(source.hwnd) &&
               IsWindowEnabled(source.hwnd) && (GetWindowLongPtrW(source.hwnd, GWL_STYLE) & WS_MINIMIZEBOX);
    };
    if (!valid()) return false;
    if (canAnimate(input, tile, edge, dpi)) {
        auto next = std::make_unique<State>();
        if (next->create(input, tile, edge, true) && next->prepare(source)) {
            next->motion.begin(motionTime());
            ++flightSerial;
            state = std::move(next);
        }
    }
    if (valid() && PostMessageW(source.hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0)) return true;
    close();
    return false;
}

uint64_t WindowEffects::flightSession() const
{
    return state && state->flight && !state->dismissed ? flightSerial : 0;
}

bool WindowEffects::turnBack(uint64_t session, const IconSource& current, RECT tile, unsigned edge)
{
    // A delayed request cannot interrupt a newer flight, even for the same HWND.
    if (!session || session != flightSession() || !genie::sameTarget(state->cards[0].source, current))
        return false;
    if (!state->visible() || !excluded(state->popup) || !usable(state->input, current) ||
        !IsWindowEnabled(current.hwnd) || !state->sameDisplay() || theme::colors().contrast ||
        !EqualRect(&tile, &state->anchor) || edge != state->edge) {
        close();
        return false;
    }
    state->motion.turnBack(motionTime());
    return true;
}

std::optional<WindowEffects::Restore> WindowEffects::tickMotion()
{
    if (!state || state->advance(state->flight ? motionTime() : AnimationSeconds())) return {};
    std::optional<Restore> ready;
    if (state->landed && flightSession()) {
        const auto& source = state->cards[0].source;
        if (IsWindowEnabled(source.hwnd))
            ready = Restore{flightSerial, source.app, source.token, source.hwnd, source.pid};
    }
    // Only the owner can activate. No callback survives teardown or F4.
    close();
    return ready;
}

void WindowEffects::tick() { tickMotion(); }

} // namespace vitra::dock
