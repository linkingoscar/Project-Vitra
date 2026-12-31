// Interact only with a private menu and a dummy owner. No real launch targets.
#include "menu.h"

#include <cstdio>
#include <stdexcept>
#include <string_view>

namespace {
using namespace vitra::dock;

void require(bool ok, const char* reason)
{
    if (!ok) throw std::runtime_error(reason);
}

void placement()
{
    const RECT work{-1800, -1150, -420, -240};
    for (const float dpi : {1.f, 1.25f, 1.5f, 2.f}) {
        const auto box = menu_layout::place(work, -1750, -350, dpi, 2050);
        require(box.bounds.left == work.left && box.bounds.bottom == -350 &&
                box.shown == 10 && box.line == std::lround(36 * dpi), "bottom Dock placement");
        const auto top = menu_layout::place(work, -400, -1190, dpi, 2050);
        require(top.bounds.top == work.top && top.bounds.right == work.right &&
                top.bounds.bottom <= work.bottom && top.shown == 10, "top taskbar placement");
    }
    const auto tiny = menu_layout::place({3, 7, 74, 27}, 80, 52, 2, 20);
    require(tiny.bounds.left >= 3 && tiny.bounds.top >= 7 && tiny.bounds.right <= 74 &&
            tiny.bounds.bottom <= 27 && tiny.shown == 1 && tiny.line > 0, "tiny work area");
    const RECT pixel{-2, -4, -1, -3};
    const auto one = menu_layout::place(pixel, -2, -4, 1, 10);
    require(one.shown == 1 && one.line == 1 && !one.pad && EqualRect(&one.bounds, &pixel),
            "one-pixel work area");
    // A menu fitting exactly above its anchor stays there. One less pixel
    // flips it below, without covering the anchor or dropping the final row.
    const int x = -1109, boundary = work.top + 2 * 8 + 5 * 36;
    const auto fit = menu_layout::place(work, x, boundary, 1, 5);
    const auto flip = menu_layout::place(work, x, boundary - 1, 1, 5);
    require(fit.bounds.top == work.top && fit.bounds.bottom == boundary && fit.shown == 5 &&
            flip.bounds.top == boundary - 1 && flip.shown == 5 && flip.bounds.left == x - 152 &&
            flip.bounds.right == x + 152, "anchor flip threshold");
    const auto odd = menu_layout::place(work, x, -620, 1.0625f, 10);
    require(odd.bounds.left == x - 161 && odd.bounds.right == x + 162 && odd.bounds.bottom == -620,
            "odd-width menu drifted on a negative-origin monitor");
    const auto tied = menu_layout::place({-300, -135, 282, 65}, 0, -35, 1, 40);
    require(tied.bounds.bottom == -35 && tied.shown == 2 &&
            tied.bounds.bottom - tied.bounds.top == 2 * tied.pad + tied.shown * tied.line,
            "equal short viewports must prefer complete rows above");
    require(!menu_layout::place({}, 0, 0, 1, 2).shown, "empty work area");
}

void scrolling()
{
    const RECT work{0, 0, 1024, 768};
    menu_layout::List list;
    list.reset(2050, menu_layout::place(work, 512, 640, 1.25f, 2050));
    for (int i = 0; i < 3; ++i)
        require(!list.wheel(-30, 3, 100 + i, false) && list.current == 0, "premature wheel step");
    require(list.wheel(-30, 3, 104, false) && list.current == 3, "precision wheel accumulation");
    require(list.scroll.Step(120) && list.offset() > 0 && list.offset() < 3 * list.line,
            "motion did not interpolate");
    require(list.hit(0) == list.offset() / list.line &&
            list.hit(list.line - list.offset() % list.line) == list.hit(0) + 1, "hit during animation");
    for (int frame = 1; list.scroll.Step(120 + frame * 16); ++frame)
        require(frame < 60, "wheel did not settle");
    require(list.hit(0) == 3 && list.hit(list.line * list.shown) == -1, "row clipping");
    require(!list.wheel(-120, WHEEL_PAGESCROLL, 1300, true) && list.current == 13 && list.hit(0) == 13,
            "reduced motion or page setting ignored");
    list.select(2049);
    require(!list.wheel(-120, 3, 1400, false) && list.current == 2049 &&
            list.hit(list.line * list.shown - 1) == 2049, "wheel wrapped at bottom");
    list.reset(3, menu_layout::place(work, 512, 640, 1, 3));
    require(!list.scroll.Scrolls() && list.hit(0) == 0 && list.current == 0, "old scroll survived replacement");
    list.wheel(-120, 3, 1500, false);
    require(list.current == 1, "short menu moved more than one row");
    list.wheel(-90, 3, 1510, false);
    list.select(0);
    list.wheel(-30, 3, 1520, false);
    require(list.current == 0, "keyboard selection inherited partial wheel motion");
    list.wheel(30, 3, 1530, false);
    list.wheel(-90, 3, 1540, false);
    require(list.current == 0, "opposite precision deltas failed to cancel");
    list.wheel(-30, 3, 1550, false);
    require(list.current == 1, "a complete wheel notch was lost");
}

unsigned selected{}, dismissed{};
LRESULT CALLBACK ownerProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == Menu::selected) { ++selected; return 0; }
    if (msg == Menu::dismissed) { ++dismissed; return 0; }
    return DefWindowProcW(hwnd, msg, w, l);
}

void interaction()
{
    WNDCLASSW wc{};
    wc.lpfnWndProc = ownerProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"VitraTestMenuOwner";
    require(RegisterClassW(&wc) != 0, "register menu owner");
    Menu menu;
    struct Owner {
        HWND window{};
        ~Owner() { if (window) DestroyWindow(window); }
    } owner{CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1,
                             nullptr, nullptr, wc.hInstance, nullptr)};
    require(owner.window && menu.create(owner.window), "create private menu");
    const auto show = [&] {
        std::vector<Row> rows{{L"Alpha command", Action::Index}};
        for (unsigned i = 1; i < 2050; ++i) rows.push_back({L"Item " + std::to_wstring(i), Action::Select, i});
        rows[230].text = L"Alpha";
        rows[320].text = L"Apex";
        menu.show(std::move(rows), 400, 540, {0, 0, 800, 600}, 1);
        require(IsWindowVisible(menu.window), "menu did not open");
        UpdateWindow(menu.window);
    };
    const auto key = [&](WPARAM code) { SendMessageW(menu.window, WM_KEYDOWN, code, 0); };
    show();
    key(VK_END);
    key(VK_PRIOR);
    key(VK_RETURN);
    require(selected == 1 && menu.chosen.value == 2039 && !IsWindowVisible(menu.window), "page up and choose");
    show();
    for (const wchar_t c : std::wstring_view(L"ape")) {
        key(WPARAM(c - L'a' + L'A'));
        SendMessageW(menu.window, WM_CHAR, c, 0);
    }
    key(VK_RETURN);
    require(selected == 2 && menu.chosen.value == 320, "typing did not find an application");
    show();
    key(VK_END);
    const auto point = MAKELPARAM(30, 8 + 18);
    SendMessageW(menu.window, WM_LBUTTONDOWN, MK_LBUTTON, point);
    SendMessageW(menu.window, WM_LBUTTONUP, 0, MAKELPARAM(30, 8 + 54));
    require(selected == 2 && IsWindowVisible(menu.window), "press and release on different rows chose an action");
    SendMessageW(menu.window, WM_LBUTTONDOWN, MK_LBUTTON, point);
    SendMessageW(menu.window, WM_LBUTTONUP, 0, point);
    require(selected == 3 && menu.chosen.value == 2040, "scrolled pointer hit");
    show();
    key(VK_ESCAPE);
    require(dismissed == 1 && selected == 3 && !IsWindowVisible(menu.window) &&
            GetCapture() != menu.window, "Escape did not dismiss the menu and release capture");
}
} // namespace

int main()
{
    try {
        placement();
        scrolling();
        interaction();
        std::puts("Dock menu: work area, wheel, reduced motion, type-ahead, focus and hit testing passed");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Dock menu: %s\n", e.what());
        return 1;
    }
}
