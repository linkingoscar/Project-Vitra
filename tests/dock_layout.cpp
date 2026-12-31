#include "art.h"
#include "layout.h"
#include "visuals.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace {
using namespace vitra::dock;

void check(bool ok, const char* reason)
{
    if (!ok) {
        std::fprintf(stderr, "Dock layout: %s\n", reason);
        std::exit(EXIT_FAILURE);
    }
}

void placement(float dpi)
{
    // The negative origin and odd width exercise both axes and centring.
    const RECT work{-2305, -1430, -202, -70};
    const auto p = layout::place(work, dpi, 6, 0);
    const RECT r = p.panel;
    const LONG w = r.right - r.left, h = r.bottom - r.top;
    check(p.count == 6 && p.start == 0 && p.dpi == dpi, "six pinned apps");
    check(w == std::lround(464 * dpi) && h == std::lround(80 * dpi), "panel dimensions");
    check(r.left == work.left + (work.right - work.left - w) / 2 &&
          r.bottom == work.bottom - std::lround(12 * dpi), "reserved work area or centring");

    Art art;
    art.tiles.resize(p.count);
    const auto layer = layout::overlayHeight(dpi);
    for (int i = 0; i <= p.count; ++i) {
        art.focused = i;
        check(!layout::advance(art, dpi, std::nullopt, 0, false, true), "initial layout kept timer running");
        const auto anchor = layout::menuAnchor(r, i, art, dpi);
        const LONG x = anchor.x - r.left;
        check(std::abs(x - layout::centerX(i, p.count, w, dpi)) <= 1 &&
              anchor.y == r.top - std::lround(16 * dpi), "menu anchor");
        const auto tile = tileRect(i, w, layer, dpi, art);
        const auto top = tile.top - (layer - h);
        check(top >= 0 && tile.bottom <= layer && tile.left >= 0 && tile.right <= w,
              "hover left the input window");
        check((tile.left + tile.right) / 2 == x &&
              layout::hit({x, top}, art, dpi) == i &&
              layout::hit({tile.left, h / 2}, art, dpi) == i &&
              layout::hit({tile.right - 1, h / 2}, art, dpi) == i &&
              layout::hit({x, h / 2}, art, dpi) == i, "tile and hit grid disagree");
    }
    check(layout::hit({0, h / 2}, art, dpi) == -1 && layout::hit({w - 1, h / 2}, art, dpi) == -1 &&
          layout::hit({w / 2, -1}, art, dpi) == -1 && layout::hit({w / 2, h - 1}, art, dpi) == -1,
          "padding intercepted a click");

    // Walk every physical pixel. Even the enlarged top corners must remain
    // usable and selecting the V button must never magnify a launcher.
    art.focused = -1;
    for (LONG px = std::lround(11 * dpi); px < w - 11 * dpi; ++px) {
        art.hovered = layout::hit({px, h / 2}, art, dpi);
        check(!layout::advance(art, dpi, px, 16, false, true), "snapped wave failed to settle");
        LONG previous = 0;
        for (int i = 0; i <= p.count; ++i) {
            const auto tile = tileRect(i, w, h, dpi, art);
            check(tile.left > previous && tile.top >= 0 && tile.right < w && tile.bottom <= h,
                  "adjacent icons overlapped or left the plate");
            check(layout::hit({tile.left, tile.top}, art, dpi) == i &&
                  layout::hit({tile.right - 1, tile.top}, art, dpi) == i, "moving target mismatch");
            previous = tile.right;
        }
    }
    check(art.hovered == p.count && art.menuZoom.value == 1, "V not selected");
    for (const auto& tile : art.row.tiles())
        check(tile.size == layout::iconSize, "menu moved application row");
}

void paging()
{
    const RECT work{0, 0, 302, 400};
    const auto p = layout::place(work, 1, 8, 0);
    check(p.slots == 3 && p.count == 3 && p.panel.left == 12, "page capacity");
    const auto end = layout::place(work, 1, 8, 7);
    check(end.start == 6 && end.count == 2 && end.panel.left == 43, "short last page");
    check(layout::pageStart(6, 3, 8, 1) == 6 && layout::pageStart(6, 3, 8, -1) == 3 &&
          layout::pageStart(0, 3, 8, -1) == 0 && layout::pageStart(0, 3, 8, 1) == 3,
          "page navigation");
    check(layout::place(work, 1, 3, 6).start == 0 && layout::pageStart(-1, 0, 0, 1) == 0,
          "stale page after removal");
    for (const auto area : {RECT{0, 0, 73, 400}, RECT{-300, 15, -100, 66}, RECT{0, 0, 1, 1}}) {
        const auto tiny = layout::place(area, 2, 8, 0);
        const auto& r = tiny.panel;
        check(tiny.dpi > 0 && tiny.count >= 1 && tiny.count <= tiny.slots &&
              r.left >= area.left && r.top >= area.top && r.right <= area.right && r.bottom <= area.bottom &&
              !IsRectEmpty(&r), "narrow work area");
    }
    const auto empty = layout::place({}, 1, 6, 0);
    const auto isolated = layout::place(work, 1, 0, 42);
    check(isolated.count == 0 && isolated.start == 0 && isolated.panel.right - isolated.panel.left == layout::ends &&
          layout::hit({52, 30}, Art{}, 1) == 0, "isolated profile lost the recovery menu");
    check(IsRectEmpty(&empty.panel) && empty.count == 0 && empty.slots == 1 && empty.dpi > 0 &&
          layout::place({0, 0, 9, -1}, 1, 6, 0).count == 0 && layout::place(work, 1, 0, 0).count == 0,
          "empty work area or scene");
    check(layout::place(work, std::numeric_limits<float>::quiet_NaN(), 6, 0).dpi == 1 &&
          layout::hit({1, 2}, Art{}, 0) == -1, "invalid scale");
}

void customLayout(float dpi)
{
    const RECT work{-2081, -680, -500, -5};
    for (const auto style : {VgDockStyle{1, 32, 8, 4, 100, 0}, VgDockStyle{2, 64, 28, 48, 100, 0},
                             VgDockStyle{0, 53, 17, 24, 50, 0}}) {
        Art art;
        const DockMetrics m{style};
        art.metrics = m;
        const auto p = layout::place(work, dpi, 40, 0, m);
        const auto panel = p.panel;
        const LONG w = panel.right - panel.left, h = panel.bottom - panel.top;
        check(w == std::lround((92 + (style.icon_dip + style.spacing) * p.count) * dpi) &&
              h == std::lround((36 + style.icon_dip) * dpi) &&
              panel.bottom == work.bottom - std::lround(style.margin * dpi), "custom panel dimensions");
        const LONG spare = work.right - work.left - w, inset = std::lround(12 * dpi);
        const LONG offset = style.alignment == 1 ? inset : style.alignment == 2 ? spare - inset : spare / 2;
        check(panel.left == work.left + offset, "custom horizontal alignment");
        const auto next = layout::place(work, dpi, 40, layout::pageStart(0, p.slots, 40, 1), m);
        check(next.start == p.slots && next.count > 0, "custom page size lost the next app");
        const auto tiny = layout::place({-35, 50, 41, 128}, dpi, 40, 0, m);
        check(tiny.count == 1 && tiny.panel.left >= -35 && tiny.panel.right <= 41 &&
              tiny.panel.bottom <= 128 && tiny.panel.bottom - layout::overlayHeight(tiny.dpi, m) >= 50,
              "custom Dock escaped a narrow work area");
        art.tiles.resize(p.count);
        const double peak = m.icon + std::min(16u, style.spacing - 2) * style.intensity / 100.;
        for (int hot = 0; hot <= p.count; ++hot) {
            art.hovered = hot;
            layout::advance(art, dpi, {}, 0, false, true);
            check(art.row.tiles().size() == art.tiles.size(), "invalid custom hover grid");
            if (hot < p.count)
                check(std::abs(art.row.tiles()[hot].size - peak) < .001, "incorrect custom zoom");
            LONG right{};
            for (int i = 0; i <= p.count; ++i) {
                auto r = tileRect(i, w, h, dpi, art);
                auto anchor = layout::menuAnchor(panel, i, art, dpi);
                check(r.left >= right && r.top >= 0 && r.right <= w && r.bottom <= h &&
                      layout::hit({r.left, r.top}, art, dpi) == i &&
                      layout::hit({r.right - 1, r.bottom - 1}, art, dpi) == i &&
                      anchor.x == panel.left + (r.left + r.right) / 2,
                      "custom zoom, hit target and popup diverged");
                right = r.right;
            }
        }
    }
}

void allEdges(float dpi)
{
    const RECT work{-2093, -1393, -323, -70};
    for (unsigned edge = 0; edge < 4; ++edge) {
        for (unsigned align = 0; align < 3; ++align) {
            Art art;
            auto& m = art.metrics;
            m.edge = edge;
            m.alignment = align;
            const bool side = edge >= 2;
            const auto paged = layout::place(work, dpi, 40, 39, m);
            check(paged.start > 0 && paged.start + paged.count == 40 && paged.count <= paged.slots,
                  "edge paging lost the last item");
            const auto placed = layout::place(work, dpi, 4, 0, m);
            const auto r = placed.panel;
            const LONG w = r.right - r.left, h = r.bottom - r.top;
            const LONG length = side ? h : w, depth = side ? w : h;
            const LONG along = side ? r.top - work.top : r.left - work.left;
            const LONG spare = (side ? work.bottom - work.top : work.right - work.left) - length;
            const LONG margin = edge == 2 ? r.left - work.left : edge == 3 ? work.right - r.right :
                                edge == 1 ? r.top - work.top : work.bottom - r.bottom;
            const LONG inset = std::lround(12 * dpi);
            check(placed.count == 4 && placed.dpi == dpi && margin == inset &&
                  along == (align == 1 ? inset : align == 2 ? spare - inset : spare / 2) &&
                  depth == std::lround(80 * dpi) && length == std::lround(340 * dpi),
                  "wrong work area, dimensions or alignment on a Dock edge");
            const auto layer = layout::overlayRect(r, dpi, m);
            check(layer.left >= work.left && layer.right <= work.right &&
                  layer.top >= work.top && layer.bottom <= work.bottom, "art outside monitor work area");
            art.tiles.resize(placed.count);
            for (int i = 0; i <= placed.count; ++i) {
                art.hovered = i;
                const auto cursor = layout::centerX(i, placed.count, length, dpi, m);
                layout::advance(art, dpi, cursor, 0, false, true);
                const auto tile = tileRect(i, w, h, dpi, art);
                auto painted = tileRect(i, layer.right - layer.left, layer.bottom - layer.top, dpi, art);
                OffsetRect(&painted, layer.left - r.left, layer.top - r.top);
                check(EqualRect(&tile, &painted) && tile.left >= 0 && tile.right <= w &&
                      tile.top >= 0 && tile.bottom <= h &&
                      layout::hit({tile.left, tile.top}, art, dpi) == i &&
                      layout::hit({tile.right - 1, tile.bottom - 1}, art, dpi) == i,
                      "edge magnification, hit bounds and painting disagree");
                const LONG gap = std::lround(16 * dpi);
                const auto at = layout::menuAnchor(r, i, art, dpi);
                check(side ? (at.y == r.top + (tile.top + tile.bottom) / 2 &&
                              at.x == (edge == 2 ? r.right + gap : r.left - gap)) :
                             (at.x == r.left + (tile.left + tile.right) / 2 &&
                              at.y == (edge == 1 ? r.bottom + gap : r.top - gap)),
                      "menu did not face the work area");
                check(!layout::advance(art, dpi, cursor, 16, false, true) && !art.motionChanged,
                      "edge layout repainted stationary tiles");
            }
        }
    }
}

void artPixels()
{
    Gdiplus::GdiplusStartupInput options;
    ULONG_PTR token{};
    check(Gdiplus::GdiplusStartup(&token, &options, nullptr) == Gdiplus::Ok, "GDI+ startup");
    // An asymmetric replacement for the built-in folder catches mirrored,
    // rotated or ignored icon packs independently of Windows system icons.
    std::vector<uint8_t> icon(48 * 48 * 4, 255);
    for (int y = 0; y < 48; ++y) for (int x = 0; x < 48; ++x) {
        auto* pixel = icon.data() + (48 * y + x) * 4;
        pixel[0] = x < 24 ? 0 : 255;
        pixel[1] = y < 24 ? 0 : 255;
    }
    Art art;
    art.tiles.push_back({1, L"Folder", 1, false, {48, 48, std::move(icon)}});
    art.hovered = 0;
    for (unsigned edge = 0; edge < 4; ++edge) {
        art.metrics.edge = edge;
        const auto panel = layout::place({0, 0, 1024, 768}, 1, 1, 0, art.metrics).panel;
        const auto overlay = layout::overlayRect(panel, 1, art.metrics);
        const int w = overlay.right - overlay.left, h = overlay.bottom - overlay.top;
        const auto paint = [&](unsigned count, bool attention) {
            art.tiles[0].count = count;
            art.tiles[0].attention = attention;
            std::vector<uint32_t> image(w * h);
            paintArt(image.data(), w, h, 1, art);
            return image;
        };
        const auto plain = paint(1, false);
        const auto tile = tileRect(0, w, h, 1, art);
        // Compare channel polarity, ignoring harmless resampling roundoff.
        check((plain[(tile.top + 10) * w + tile.left + 10] & 0x80808080) == 0x80800000 &&
              (plain[(tile.top + 10) * w + tile.right - 10] & 0x80808080) == 0x80800080 &&
              (plain[(tile.bottom - 10) * w + tile.left + 10] & 0x80808080) == 0x80808000,
              "icon orientation or override");
        const int hintX = edge == 2 ? 120 : edge == 3 ? w - 120 : 47;
        const int hintY = edge == 0 ? h - 120 : edge == 1 ? 120 : 47;
        check(plain[hintY * w + hintX] >> 24, "missing or misplaced edge tooltip");
        const auto group = paint(3, false);
        check(plain != group && group != paint(12, false) && plain != paint(1, true),
              "window count and attention badges were not painted");
    }
    Gdiplus::GdiplusShutdown(token);
}

void animation()
{
    static_assert(layout::framePeriod(160) == .00625 && layout::framePeriod(240) < layout::framePeriod(160));
    static_assert(layout::framePeriod(0) == layout::framePeriod(60) && layout::framePeriod(1) == 1. / 60.);
    Art art;
    art.tiles.resize(4);
    art.hovered = 1;
    layout::advance(art, 1, 109, 0, false, true);
    const auto peak = art.row.tiles()[1].size;
    const auto neighbour = art.row.tiles()[2].size;
    check(layout::hit({135, 41}, art, 1) == 1, "test did not remain in one slot");
    layout::advance(art, 1, 135, 16, false, true);
    check(art.row.tiles()[1].size < peak && art.row.tiles()[2].size > neighbour,
          "moving within one slot did not change the wave");
    layout::advance(art, 1, 140, 16, false, true);
    check(std::abs(art.row.tiles()[1].size - art.row.tiles()[2].size) < .00001,
          "wave jumped at the midpoint");
    layout::setPressed(art, 1, false);
    check(!layout::advance(art, 1, 140, 16, false, true) && art.row.tiles()[1].size > layout::iconSize &&
          art.row.tiles()[2].size > layout::iconSize, "a click collapsed the wave before dragging");
    art.hovered = 2;
    check(!layout::advance(art, 1, 140, 0, false), "drag kept timer running");
    for (const auto& tile : art.row.tiles())
        check(tile.size == layout::iconSize, "drag carried stale zoom");
    layout::setPressed(art, -1, false);
    check(art.released == -1 && art.pressDepth.value == 0, "drop rebounded on the wrong tile");
    for (const double hz : {30., 60., 120., 144., 160., 240.}) {
        art.resetMotion();
        art.hovered = 0;
        int frames = 0;
        while (layout::advance(art, 1, 47, 1000 / hz, false))
            check(++frames < hz, "animation did not settle");
        check(frames > 0 && std::abs(art.row.tiles()[0].size - layout::maxIconSize) < .001,
              "full emphasis");
        check(!layout::advance(art, 1, 47, 1000 / hz, false) && !art.motionChanged,
              "stationary pointer requested another paint");
        art.hovered = -1;
        check(layout::advance(art, 1, std::nullopt, 0, false) && art.motionChanged,
              "tooltip dismissal did not redraw");
        frames = 0;
        while (layout::advance(art, 1, std::nullopt, 1000 / hz, false))
            check(++frames < hz, "timer after pointer leave");
        for (const auto& tile : art.row.tiles())
            check(tile.size == layout::iconSize, "row did not return to idle");
    }
}

void springs(double hz)
{
    constexpr float dpi = 1.5f;
    constexpr int count = 3, width = 417, height = 120;
    Art art;
    art.tiles.resize(count);
    const auto bounds = [&](int index) { return tileRect(index, width, height, dpi, art); };
    const auto side = [&](int index) {
        const auto r = bounds(index);
        return r.right - r.left;
    };
    const auto settle = [&](int index) {
        for (int i = 0; i < hz; ++i) {
            const bool moving = layout::advance(art, dpi, {}, 1000 / hz, false);
            const auto r = bounds(index);
            check(art.pressDepth.value >= 0 && art.pressDepth.value <= 1 &&
                  art.menuZoom.value >= 0 && art.menuZoom.value <= 1, "spring escaped its bounds");
            check(layout::hit({r.left, r.top}, art, dpi) == index &&
                  layout::hit({r.right - 1, r.bottom - 1}, art, dpi) == index,
                  "spring lost hit target");
            if (!moving) {
                check(!layout::advance(art, dpi, {}, 1000 / hz, false) && !art.motionChanged,
                      "spring repainted at rest");
                return;
            }
        }
        check(false, "spring did not settle");
    };
    for (const int index : {1, count}) {
        art.hovered = index;
        settle(index);
        const auto full = side(index);
        check(full == (index == count ? 66 : 90), "incorrect zoomed diameter");
        layout::setPressed(art, index, false);
        const auto tap = side(index);
        check(tap < full, "short tap gave no immediate feedback");
        layout::setPressed(art, -1, false);
        check(side(index) == tap && art.released == index, "tap did not rebound from its own size");
        settle(index);
        check(side(index) == full && art.released < 0, "tap left residual pressure");
        layout::setPressed(art, index, false);
        check(layout::advance(art, dpi, {}, 16, false) && side(index) < tap, "press did not progress");
        settle(index);
        check(side(index) == std::lround(full * .91) && art.pressDepth.velocity == 0, "held size");
        layout::setPressed(art, -1, false);
        check(layout::advance(art, dpi, {}, 16, false) && side(index) < full, "instant rebound");
        settle(index);
        check(side(index) == full, "rebound changed full size");
        layout::setPressed(art, index, false);
        layout::setPressed(art, -1, false);
        layout::advance(art, dpi, {}, 500, false);
        check(art.motionChanged, "a delayed frame lost the release paint");
        settle(index);
    }
    art.hovered = -1;
    check(layout::advance(art, dpi, {}, 16, false) && art.menuZoom.velocity < 0, "V did not shrink");
    const float falling = art.menuZoom.value;
    art.hovered = count;
    check(layout::advance(art, dpi, {}, 1, false) && art.menuZoom.value < falling,
          "reversing V discarded velocity");
    layout::setPressed(art, count, false);
    check(!layout::advance(art, dpi, {}, 0, true) && art.menuZoom.value == 0 &&
          art.pressDepth.value == 1 && art.menuZoom.velocity == 0 && art.pressDepth.velocity == 0,
          "reduced motion left a spring running");
    layout::setPressed(art, -1, true);
    check(side(count) == 54 && art.released < 0, "reduced release deferred");
    art.resetMotion();
    check(art.menuZoom.value == 0 && art.pressDepth.value == 0, "page retained animation state");
}

void reducedMotion(float dpi, bool systemReduced)
{
    Art art;
    if (!systemReduced) art.metrics.strength = 0;
    constexpr int count = 3;
    art.tiles.resize(count);
    const int width = std::lround((layout::ends + count * layout::pitch) * dpi);
    const int height = layout::overlayHeight(dpi);
    const auto bounds = [&](int index) { return tileRect(index, width, height, dpi, art); };
    layout::advance(art, dpi, {}, 0, systemReduced);
    RECT rest[count + 1]{};
    for (int i = 0; i <= count; ++i) rest[i] = bounds(i);
    for (int hot : {1, count}) {
        for (bool keyboard : {false, true}) {
            art.hovered = keyboard ? -1 : hot;
            art.focused = keyboard ? hot : -1;
            const auto x = layout::centerX(hot, count, width, dpi);
            // Toggling the system preference also clears an already settled zoom.
            art.metrics.strength = 1;
            layout::advance(art, dpi, x, 0, false, true);
            const auto zoomed = bounds(hot);
            check(!EqualRect(&zoomed, &rest[hot]), "normal motion lost magnification");
            if (!systemReduced) art.metrics.strength = 0;
            check(!layout::advance(art, dpi, x, 0, systemReduced) && art.motionChanged,
                  "reduced motion did not clear previous zoom immediately");
            for (int i = 0; i <= count; ++i) {
                const auto tile = bounds(i);
                check(EqualRect(&tile, &rest[i]), "reduced motion moved an icon");
            }
            check(!layout::advance(art, dpi, x + 1, 16, systemReduced) && !art.motionChanged &&
                  art.focused == (keyboard ? hot : -1) && art.hovered == (keyboard ? -1 : hot),
                  "static pointer kept requesting frames or lost focus");
            layout::setPressed(art, hot, systemReduced);
            const auto down = bounds(hot);
            check(!EqualRect(&down, &rest[hot]) && !layout::advance(art, dpi, x, 16, systemReduced),
                  "reduced press feedback missing or animated");
            layout::setPressed(art, -1, systemReduced);
            const auto up = bounds(hot);
            check(EqualRect(&up, &rest[hot]) && art.released == -1 &&
                  !layout::advance(art, dpi, x, 16, systemReduced), "reduced release rebounded");
        }
    }
}
} // namespace

int main()
{
    for (float dpi : {1.f, 1.25f, 1.5f, 2.f}) {
        placement(dpi);
        customLayout(dpi);
        allEdges(dpi);
        reducedMotion(dpi, true);
        reducedMotion(dpi, false);
    }
    std::puts("Dock settings: alignment, size, gaps, custom zoom, pagination and zero motion passed");
    paging();
    artPixels();
    animation();
    for (const double hz : {30., 60., 120., 144., 160., 240.}) springs(hz);
    std::puts("Dock work area, pagination, tile hits, menu anchors, wave and press springs passed");
}
