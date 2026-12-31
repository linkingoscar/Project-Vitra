#include "art.h"
#include "layout.h"

#include <array>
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
    art.emphasis.resize(p.count + 1);
    const auto layer = layout::overlayHeight(dpi);
    for (int i = 0; i <= p.count; ++i) {
        const auto anchor = layout::menuAnchor(r, i, p.count, dpi);
        const LONG x = anchor.x - r.left;
        check(x == (i == p.count ? w - std::lround(40 * dpi) : std::lround((47 + 62 * i) * dpi)) &&
              anchor.y == r.top - std::lround(16 * dpi), "menu anchor");
        check(!layout::advance(art.emphasis, i, 0, true), "reduced motion kept timer running");
        const auto tile = tileRect(i, w, layer, dpi, art);
        const auto top = tile.top - (layer - h);
        check(top >= 0 && tile.bottom <= layer && tile.left >= 0 && tile.right <= w,
              "hover left the input window");
        // The first icon shifts 1.1 DIP because it only has a right neighbour.
        const float tolerance = i == 0 ? 1.1f * dpi + 1 : 1.f;
        check(std::abs((tile.left + tile.right) * .5f - x) <= tolerance &&
              layout::hit({x, top}, p.count, dpi) == i &&
              layout::hit({tile.left, h / 2}, p.count, dpi) == i &&
              layout::hit({tile.right - 1, h / 2}, p.count, dpi) == i &&
              layout::hit({x, h / 2}, p.count, dpi) == i, "tile and hit grid disagree");
    }
    check(layout::hit({0, h / 2}, p.count, dpi) == -1 && layout::hit({w - 1, h / 2}, p.count, dpi) == -1 &&
          layout::hit({w / 2, -1}, p.count, dpi) == -1 && layout::hit({w / 2, h - 1}, p.count, dpi) == -1,
          "padding intercepted a click");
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
    check(IsRectEmpty(&empty.panel) && empty.count == 0 && empty.slots == 1 && empty.dpi > 0 &&
          layout::place({0, 0, 9, -1}, 1, 6, 0).count == 0 && layout::place(work, 1, 0, 0).count == 0,
          "empty work area or scene");
    check(layout::place(work, std::numeric_limits<float>::quiet_NaN(), 6, 0).dpi == 1 &&
          layout::hit({1, 2}, 6, 0) == -1, "invalid scale");
}

void animation()
{
    std::array<float, 4> one{}, many{};
    check(layout::advance(one, 1, 48, false) && std::abs(one[1] - .63212055f) < .00001f,
          "48 ms time constant");
    for (int step = 0; step < 6; ++step) layout::advance(many, 1, 8, false);
    for (size_t i = 0; i < many.size(); ++i)
        check(std::abs(one[i] - many[i]) < .00001f, "uneven frame timing");
    check(layout::advance(many, 2, 12, false) && many[1] < one[1] && many[2] > one[2],
          "rapid direction change");
    for (const double hz : {60., 120., 144.}) {
        many.fill(0);
        int frames = 0;
        while (layout::advance(many, 0, 1000 / hz, false))
            check(++frames < hz, "animation did not settle");
        check(many == std::array{1.f, .22f, 0.f, 0.f}, "first tile target");
        check(!layout::advance(many, -1, 0, true) && many == std::array<float, 4>{},
              "reduced motion on pointer leave");
        check(!layout::advance(many, 3, 0, true) && many == std::array{0.f, 0.f, .22f, 1.f},
              "reduced motion on menu focus");
        check(!layout::advance(many, -1, 1000, false) && many == std::array<float, 4>{},
              "timer after pointer leave");
    }
}
} // namespace

int main()
{
    for (float dpi : {1.f, 1.25f, 1.5f, 2.f}) placement(dpi);
    paging();
    animation();
    std::puts("Dock work area, pagination, tile hits, menu anchors and motion passed");
}
