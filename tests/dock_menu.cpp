// Interact only with a private menu and a dummy owner. No real launch targets.
#include "menu.h"
#include "visuals.h"

#include <cstdio>
#include <stdexcept>
#include <string_view>
#include <utility>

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
        using vitra::lume_dock::Edge;
        const auto below = menu_layout::place(work, -1000, -960, dpi, 1, Edge::Top);
        const auto left = menu_layout::place(work, -1600, -690, dpi, 3, Edge::Left);
        const auto right = menu_layout::place(work, -650, -270, dpi, 10, Edge::Right);
        require(below.bounds.top == -960 && below.shown == 1 &&
                left.bounds.left == -1600 && left.shown == 3 &&
                std::abs(left.bounds.top + left.bounds.bottom + 1380) <= 1 &&
                right.bounds.right == -650 && right.shown == 10 && right.bounds.bottom == work.bottom,
                "explicit Dock edges must open inward, including a one-row menu");
        const auto narrow = menu_layout::place(work, -500, -800, dpi, 20, Edge::Left);
        require(narrow.bounds.left == -500 && narrow.bounds.right == work.right && narrow.shown > 0,
                "side menu escaped narrow workspace");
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

unsigned selected{}, dismissed{}, presentation{};
WPARAM lastTicket{};
uint64_t chosen{};
bool replayed{};
LRESULT CALLBACK ownerProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == Menu::selected) {
        auto& menu = *reinterpret_cast<Menu*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (lastTicket && menu.take(lastTicket)) replayed = true;
        if (const auto row = menu.take(w)) {
            ++selected;
            chosen = row->value;
            lastTicket = w;
            if (menu.take(w)) replayed = true;
        }
        return 0;
    }
    if (msg == Menu::dismissed) { ++dismissed; return 0; }
    if (msg == WM_KEYDOWN && w == VK_F4) { ++presentation; return 0; }
    return DefWindowProcW(hwnd, msg, w, l);
}

void themePixels(HWND window)
{
    namespace theme = vitra::theme;
    require(theme::resolve(2, false).panel == theme::resolve(0, true).panel &&
            theme::resolve(2, true).panel == theme::resolve(1, false).panel,
            "system setting overrode explicit mode or could not follow Explorer");
    RECT r{};
    require(GetClientRect(window, &r) && r.right >= 270 && r.bottom >= 116, "unexpected menu bounds");
    // Ask only our dummy command list to paint into a private 32-bit DIB.
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), r.right, -r.bottom, 1, 32, BI_RGB};
    void* pixels{};
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    auto previous = SelectObject(dc, bitmap);
    require(dc && bitmap && previous && pixels, "menu DIB unavailable");
    const auto render = [&] {
        SendMessageW(window, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        require(GdiFlush() != FALSE, "menu DIB flush failed");
    };
    // Top-down 32-bit BI_RGB stores B,G,R,X. COLORREF expects R,G,B,0.
    const auto pixel = [&](int x, int y) {
        const auto& p = static_cast<const RGBQUAD*>(pixels)[y * r.right + x];
        return RGB(p.rgbRed, p.rgbGreen, p.rgbBlue);
    };
    const auto sample = [&](uint32_t mode) {
        theme::select(mode);
        render();
        return std::pair{pixel(170, 26), pixel(170, 62)};
    };
    const auto day = sample(0);
    const auto night = sample(1);
    const auto restored = sample(0);
    // Keep one captured opening. Compare the same physical status line
    // before and after hover, including the thread-local contrast branch.
    constexpr int yCenter = 8 + 2 * 36 + 18;
    const auto readable = [&](uint32_t mode, bool contrast) {
        theme::select(mode);
        if (contrast) theme::current.contrast = true;
        SendMessageW(window, WM_KEYDOWN, VK_HOME, 0);
        render();
        const auto idle = pixel(260, yCenter);
        const auto highlight = pixel(170, 26);
        SendMessageW(window, WM_MOUSEMOVE, 0, MAKELPARAM(30, yCenter));
        render();
        const auto background = pixel(260, yCenter);
        const bool high = theme::colors().contrast;
        const bool unlit = background == idle && background != highlight &&
            background != (high ? GetSysColor(COLOR_HIGHLIGHT) : theme::colors().selection) &&
            (!high || background == GetSysColor(COLOR_MENU));
        unsigned strokes{};
        double strongest{};
        COLORREF ink{};
        for (int y = yCenter - 16; y < yCenter + 16; ++y)
            for (int x = 16; x < 160; ++x) {
                const auto color = pixel(x, y);
                const auto delta = std::abs(theme::luminance(color) - theme::luminance(background));
                if (delta > strongest) { strongest = delta; ink = color; }
                if (delta > 55 && (high || std::abs(GetRValue(color) - GetBValue(color)) < 20)) ++strokes;
            }
        std::printf("Dock notice: mode=%u contrast=%d visible=%d background=%06lX idle=%06lX "
                    "highlight=%06lX menu=%06lX ink=%06lX delta=%.1f strokes=%u unlit=%d (COLORREF)\n",
                    mode, int(high), !!IsWindowVisible(window), background, idle, highlight,
                    GetSysColor(COLOR_MENU), ink, strongest, strokes, int(unlit));
        return IsWindowVisible(window) && unlit && strokes > 0;
    };
    const bool light = readable(0, false);
    const bool dark = readable(1, false);
    const bool contrast = readable(0, true);
    theme::select(0);
    SelectObject(dc, previous);
    DeleteObject(bitmap);
    DeleteDC(dc);
    require(light && dark && contrast, "status text unreadable or incorrectly highlighted");
    require(day == restored && day.first != CLR_INVALID && day.second != CLR_INVALID &&
            day.first != day.second && night.first != night.second, "missing selection or failure to restore palette");
    if (!theme::colors().contrast) {
        require(day.first == theme::resolve(0, false).selection && night.first == theme::resolve(1, false).selection &&
                theme::luminance(day.second) > 200 && theme::luminance(night.second) < 70,
                "popup did not render both illumination modes");
    }
    std::puts("Dock theme: light, dark, system mapping, popup pixels and rollback passed");
}

void disabledRows(Menu& menu, HWND owner)
{
    const auto show = [&] {
        menu.show({{L"托盘项已失效", Action::Tray, 90, false}, {L"重新读取", Action::Tray, 1},
                   {L"重复项", Action::Tray, 91, false}, {L"Alpha", Action::Select, 92, false},
                   {L"Active", Action::Select, 4}, {L"读取失败", Action::Tray, 93, false}},
                  400, 540, {0, 0, 800, 600}, 1);
    };
    const auto key = [&](WPARAM code) { SendMessageW(menu.window, WM_KEYDOWN, code, 0); };
    const auto mouse = [&](UINT msg, int index) {
        SendMessageW(menu.window, msg, msg == WM_LBUTTONDOWN ? MK_LBUTTON : 0,
                     MAKELPARAM(30, 8 + 18 + 36 * index));
    };
    auto expected = selected;
    const auto inert = [&] {
        require(selected == expected && !replayed && IsWindowVisible(menu.window),
                "notice dismissed menu or dispatched an action");
    };
    const auto accept = [&](uint64_t id) {
        key(VK_RETURN);
        ++expected;
        require(selected == expected && chosen == id && !replayed && !IsWindowVisible(menu.window),
                "navigation lost or redirected the chosen command");
    };
    // A completed query replaces the waiting row while the menu owns capture.
    menu.show({{L"正在读取托盘 · 取消", Action::Tray, 89}}, 400, 540, {0, 0, 800, 600}, 1);
    require(GetCapture() == menu.window, "waiting menu lost capture");
    show();
    require(IsWindowVisible(menu.window) && GetCapture() == menu.window, "tray reply lost capture");
    key(VK_RETURN);
    key(VK_SPACE);
    SendMessageW(owner, Menu::selected, lastTicket, 0);
    mouse(WM_LBUTTONDOWN, 0);
    mouse(WM_LBUTTONUP, 0);
    inert();
    mouse(WM_LBUTTONDOWN, 1);
    mouse(WM_MOUSEMOVE, 2);
    mouse(WM_LBUTTONUP, 1);
    mouse(WM_LBUTTONDOWN, 2);
    mouse(WM_LBUTTONUP, 1);
    mouse(WM_LBUTTONDOWN, 1);
    mouse(WM_LBUTTONUP, 2);
    key(VK_RETURN);
    inert();
    key(VK_HOME);
    UINT lines{};
    if (SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0) && lines) {
        SendMessageW(menu.window, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), 0);
        key(VK_SPACE);
        inert();
    }
    key(VK_HOME);
    key(VK_DOWN);
    accept(4);
    show();
    key(VK_END);
    key(VK_UP);
    accept(1);
    show();
    key(VK_HOME);
    key(VK_TAB);
    accept(4);
    show();
    key(VK_NEXT);
    accept(4);
    show();
    key(VK_END);
    key(VK_PRIOR);
    accept(1);
    show();
    SendMessageW(menu.window, WM_CHAR, L'a', 0);
    accept(4);
    show();
    mouse(WM_LBUTTONDOWN, 1);
    mouse(WM_LBUTTONUP, 1);
    ++expected;
    require(selected == expected && chosen == 1 && !IsWindowVisible(menu.window), "retry click was blocked");
    menu.show({{L"读取失败", Action::Tray, 94, false}}, 400, 540, {0, 0, 800, 600}, 1);
    for (const auto code : {VK_HOME, VK_DOWN, VK_TAB, VK_NEXT, VK_END, VK_UP, VK_PRIOR, VK_SPACE, VK_RETURN})
        key(code);
    inert();
    key(VK_ESCAPE);
    require(!IsWindowVisible(menu.window) && GetCapture() != menu.window, "notice trapped focus");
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
    SetWindowLongPtrW(owner.window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&menu));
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
    menu.show({{L"琉境设置…     F2", Action::MaterialEditor}, {L"演示模式     F4", Action::Presentation},
               {L"Tray · 托盘项已失效", Action::Tray, 91, false}}, 400, 540, {0, 0, 800, 600}, 1);
    themePixels(menu.window);
    key(VK_F4);
    require(presentation == 1 && dismissed == 1 && !selected && !IsWindowVisible(menu.window) &&
            GetCapture() != menu.window, "menu swallowed the presentation shortcut");
    show();
    key(VK_END);
    key(VK_PRIOR);
    key(VK_RETURN);
    require(selected == 1 && chosen == 2039 && !IsWindowVisible(menu.window), "page up and choose");
    show();
    SendMessageW(owner.window, Menu::selected, lastTicket, 0);
    require(!replayed && selected == 1, "old menu action reached the new opening");
    for (const wchar_t c : std::wstring_view(L"ape")) {
        key(WPARAM(c - L'a' + L'A'));
        SendMessageW(menu.window, WM_CHAR, c, 0);
    }
    key(VK_RETURN);
    require(selected == 2 && chosen == 320, "typing did not find an application");
    show();
    key(VK_END);
    const auto point = MAKELPARAM(30, 8 + 18);
    SendMessageW(menu.window, WM_LBUTTONDOWN, MK_LBUTTON, point);
    SendMessageW(menu.window, WM_LBUTTONUP, 0, MAKELPARAM(30, 8 + 54));
    require(selected == 2 && IsWindowVisible(menu.window), "press and release on different rows chose an action");
    SendMessageW(menu.window, WM_LBUTTONDOWN, MK_LBUTTON, point);
    SendMessageW(menu.window, WM_LBUTTONUP, 0, point);
    require(selected == 3 && chosen == 2040, "scrolled pointer hit");
    show();
    key(VK_ESCAPE);
    SendMessageW(owner.window, Menu::selected, lastTicket, 0);
    require(dismissed == 2 && selected == 3 && !replayed && !IsWindowVisible(menu.window) &&
            GetCapture() != menu.window, "Escape did not dismiss the menu and release capture");
    disabledRows(menu, owner.window);
}
} // namespace

int main()
{
    try {
        Gdiplus::GdiplusStartupInput options;
        ULONG_PTR token{};
        require(Gdiplus::GdiplusStartup(&token, &options, nullptr) == Gdiplus::Ok, "GDI+ unavailable");
        placement();
        scrolling();
        interaction();
        Gdiplus::GdiplusShutdown(token);
        std::puts("Dock menu: work area, wheel, reduced motion, type-ahead, disabled rows, focus and hit testing passed");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Dock menu: %s\n", e.what());
        return 1;
    }
}
