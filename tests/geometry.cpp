#include "geometry.h"

#include <cstdio>
#include <cstdlib>

namespace {
void check(bool ok, const char* message)
{
    if (!ok) {
        std::fprintf(stderr, "geometry: %s\n", message);
        std::exit(EXIT_FAILURE);
    }
}

bool same(RECT a, RECT b)
{
    return a.left == b.left && a.right == b.right && a.top == b.top && a.bottom == b.bottom;
}
} // namespace

int main()
{
    vitra::Geometry g;
    g.layout(1040, 650, 1);
    const RECT start = g.panel;
    check(same(g.area, {20, 74, 1020, 558}) && same(start, {300, 191, 740, 441}), "default geometry");
    check(g.radius() == 38 && g.hit({520, 316}) == HTCAPTION, "movable center");
    check(g.hit({300, 191}) == HTTRANSPARENT && g.hit({740, 316}) == HTTRANSPARENT, "corners and margins");
    check(g.hit({301, 316}) == HTLEFT && g.hit({739, 316}) == HTRIGHT, "horizontal resize");
    check(g.hit({520, 191}) == HTTOP && g.hit({520, 440}) == HTBOTTOM, "vertical resize");
    check(g.hit({317, 208}) == HTTOPLEFT && g.hit({722, 208}) == HTTOPRIGHT &&
          g.hit({317, 423}) == HTBOTTOMLEFT && g.hit({722, 423}) == HTBOTTOMRIGHT, "diagonal resize");
    check(g.hit({706, 422}) == HTBOTTOMRIGHT && g.hit({721, 407}) == HTBOTTOMRIGHT &&
          g.hit({739, 440}) == HTTRANSPARENT, "resize grip excludes transparent corner");

    g.drag(start, HTCAPTION, -2000, 5000);
    check(same(g.panel, {20, 308, 460, 558}), "drag clamped to stage");
    g.drag(start, HTCAPTION, 30, -15);
    check(same(g.panel, {330, 176, 770, 426}), "pointer-down reference");
    g.layout(2080, 1300, 2);
    check(same(g.panel, {660, 352, 1540, 852}) && g.radius() == 76, "DPI and relative center");
    g.layout(0, 0, 1);
    check(g.hit({0, 0}) == HTTRANSPARENT, "minimized");
    g.layout(200, 250, 1);
    check(same(g.panel, g.area), "stage smaller than minimum");
    g.layout(1040, 650, 1);
    check(same(g.panel, {330, 176, 770, 426}), "restored geometry");

    g.drag(start, HTTOPLEFT, 1000, 1000);
    check(same(g.panel, {510, 303, 740, 441}), "minimum size, fixed bottom right");
    g.drag(start, HTBOTTOMRIGHT, 1000, 1000);
    check(same(g.panel, {300, 191, 1020, 558}), "maximum size, fixed top left");
    g.drag(start, HTLEFT, -10, -50);
    check(same(g.panel, {290, 191, 740, 441}), "ignore perpendicular displacement");
    g.reset();
    g.zoom({410, 241}, 1.5f);
    check(same(g.panel, {245, 166, 905, 541}), "pointer-anchored wheel zoom");
    g.zoom({410, 241}, 0.01f);
    check(g.panel.bottom - g.panel.top == 138 && g.panel.right - g.panel.left >= 230, "zoom lower bound");
    g.zoom({410, 241}, 1000);
    check(g.panel.top == g.area.top && g.panel.bottom == g.area.bottom &&
          g.panel.left >= g.area.left && g.panel.right <= g.area.right, "zoom upper bound");
    std::puts("Geometry: hit testing, drag, resize, zoom, DPI and restore passed");
}
