// No desktop, COM, DWM or window creation. Only rectangle arithmetic.
#include "windows/preview.h"

#include <cstdio>
#include <stdexcept>
#include <vector>

namespace {
using namespace vitra::dock::preview;
using vitra::lume_dock::Edge;

void require(bool value, const char* reason)
{
    if (!value) throw std::runtime_error(reason);
}

bool inside(RECT box, RECT bounds)
{
    RECT clipped{};
    return IntersectRect(&clipped, &box, &bounds) && EqualRect(&clipped, &box);
}

void walk(Layout layout, size_t total)
{
    require(layout.slots && layout.slots <= capacity, "invalid page size");
    Cursor cursor{total, layout.slots};
    std::vector<bool> visited(total);
    for (;;) {
        RECT last{};
        const int count = cursor.count();
        require(count > 0 && count <= capacity, "blank page");
        for (int i = 0; i < count; ++i) {
            const auto box = layout.card(i, count);
            RECT overlap{};
            require(inside(box, layout.viewport) && !IntersectRect(&overlap, &box, &last), "card overflow");
            last = box;
            const auto pos = cursor.first() + i;
            require(pos < total && !visited[pos], "duplicate or out-of-bounds index");
            visited[pos] = true;
        }
        if (!cursor.after()) break;
        require(cursor.move(VK_NEXT) && cursor.focused() == 0, "Page Down");
    }
    require(std::find(visited.begin(), visited.end(), false) == visited.end(), "skipped window");
    require(cursor.move(VK_END) && cursor.move(VK_NEXT) && cursor.index == total - 1, "End overflow");
    require(cursor.move(VK_DOWN) && cursor.index == total - 1, "Down overflow");
    while (cursor.before()) require(cursor.move(VK_PRIOR), "Page Up");
    require(cursor.move(VK_HOME) && cursor.move(VK_LEFT) && !cursor.index, "Home underflow");
    for (size_t i = 1; i < total; ++i) require(cursor.move(VK_RIGHT) && cursor.index == i, "Right");
    for (size_t i = total - 1; i; --i) require(cursor.move(VK_UP) && cursor.index == i - 1, "Up");
    require(!cursor.move(VK_F4), "swallowed F4");
}

void paging()
{
    const RECT work{-1920, -1080, 0, 0};
    const RECT panels[]{{-1180, -100, -720, 0}, {-1180, -1080, -720, -980},
                        {-1920, -800, -1820, -340}, {-100, -800, 0, -340}};
    const Edge edges[]{Edge::Bottom, Edge::Top, Edge::Left, Edge::Right};
    for (int i = 0; i < 4; ++i) {
        for (float dpi : {1.f, 1.25f, 1.5f, 2.f}) {
            for (size_t total : {1, 4, 5, 12, 32}) {
                const auto panel = panels[i];
                const auto layout = arrange(work, panel, panel, edges[i], dpi, total);
                RECT overlap{};
                require(inside(layout.area, work) && !IntersectRect(&overlap, &layout.area, &panel), "bad anchor");
                require(layout.slots == std::min<size_t>(total, 4), "unexpected page size");
                if (total > layout.slots) {
                    const RECT bounds{0, 0, layout.area.right - layout.area.left, layout.area.bottom - layout.area.top};
                    require(inside(layout.back, bounds) && inside(layout.next, bounds) && inside(layout.counter, bounds)
                        && !IntersectRect(&overlap, &layout.viewport, &layout.next), "unreachable footer");
                }
                walk(layout, total);
            }
        }
    }
    const RECT narrow{0, 0, 254, 500}, icon{60, 440, 120, 500};
    const auto one = arrange(narrow, icon, icon, Edge::Bottom, 2, 32);
    require(one.slots == 1, "narrow workspace");
    walk(one, 32);
    require(!arrange(icon, icon, icon, Edge::Bottom, 1, 1).slots, "accepted empty space");
    require(!arrange(narrow, icon, icon, Edge::Bottom, 1, 0).slots, "accepted empty group");
    Cursor last{5, 4, 3};
    require(last.move(VK_NEXT) && last.index == 4 && last.count() == 1, "short last page");
}

void images()
{
    // MacDock picker/tests.rs and Seelen livePreview.test.ts boundary cases.
    const RECT box{0, 0, 200, 100};
    const auto check = [&](RECT source, RECT expected) {
        const auto actual = fitBox(box, source);
        require(EqualRect(&actual, &expected), "bad thumbnail scale");
    };
    check({0, 0, 2000, 500}, {0, 25, 200, 75});
    check({0, 0, 500, 1000}, {75, 0, 125, 100});
    check({0, 0, 80, 40}, {60, 30, 140, 70});
    check({}, {});
    Visible visible;
    const auto id = reinterpret_cast<HWND>(UINT_PTR(17));
    const auto touch = visible.take(id, {0, 100, 180, 140}, box, box);
    const auto constrained = visible.take(id, {-10, 80, 210, 180}, box, {30, 85, 150, 95});
    const RECT expected{30, 85, 150, 95};
    const auto duplicate = visible.take(id, box, box, box);
    require(IsRectEmpty(&touch) && EqualRect(&constrained, &expected) &&
            IsRectEmpty(&duplicate) && visible.used == 1, "clip before deduplication");
}

void selection()
{
    for (size_t count : {1, 5, 11, 12, 32}) {
        Cursor cursor{count, 4, count - 1, true};
        for (WPARAM key : {VK_NEXT, VK_END, VK_RIGHT, VK_DOWN})
            require(cursor.move(key) && cursor.reselect, "last item unguarded without moving");
        require(cursor.move(VK_HOME) && cursor.reselect == (count == 1), "Home moved or did nothing");
        cursor.reselect = true;
        for (WPARAM key : {VK_PRIOR, VK_HOME, VK_LEFT, VK_UP})
            require(cursor.move(key) && cursor.reselect, "first item unguarded without moving");
        if (count > 1) require(cursor.move(VK_NEXT) && !cursor.reselect, "page change did not reselect");
    }
    Selection click{777, 19, 1.25};
    require(!click.consume(777, 18, 1.) && !click.consume(776, 19, 1.) && !click.consume(777, 0, 1.),
            "old session, wrong token or legacy bypass");
    require(click.consume(777, 19, 1.1) && !click.consume(777, 19, 1.1), "consume once");
    require(!Selection{777, 19, 1.25}.consume(777, 19, 1.25), "expired click");
}

}

int main()
{
    try {
        paging();
        images();
        selection();
        std::puts("1/4/5/12/32 windows, four edges, 100-200% DPI, clipping and session checks passed without DWM");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Window paging: %s\n", error.what());
        return 1;
    }
    return 0;
}
