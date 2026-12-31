#include "bar.h"

#include <shellapi.h>
#include <windowsx.h>
#include <cstring>
#include <objidl.h>
using std::max;
using std::min;
#include <gdiplus.h>

namespace vitra::dock {
namespace {
constexpr UINT_PTR motion = 42;
constexpr UINT trayMessage = WM_APP + 33;
constexpr UINT raiseIcons = WM_APP + 35;
constexpr const wchar_t* apps[] = {
    L"文件资源管理器", L"Microsoft Edge", L"记事本", L"计算器", L"画图", L"设置", L"终端", L"任务管理器"
};
}

Bar::~Bar()
{
    if (tray) notify(NIM_DELETE);
    if (menu.window) DestroyWindow(menu.window);
    if (IsWindow(overlay)) DestroyWindow(overlay);
    if (original) SelectObject(dc, original);
    if (bitmap) DeleteObject(bitmap);
    if (dc) DeleteDC(dc);
    for (auto [_, icon] : icons) if (icon) DestroyIcon(icon);
    if (gdiplus) Gdiplus::GdiplusShutdown(gdiplus);
}

void Bar::notify(DWORD action)
{
    NOTIFYICONDATAW data{sizeof(data)};
    data.hWnd = input;
    data.uID = 1;
    data.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    data.uCallbackMessage = trayMessage;
    data.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101));
    wcscpy_s(data.szTip, L"Vitra Dock · 左键聚焦，右键打开菜单");
    tray = Shell_NotifyIconW(action, &data) && action != NIM_DELETE;
}

bool Bar::create()
{
    auto initial = host.takeScene();
    if (!initial) return false;
    scene = *initial;
    Gdiplus::GdiplusStartupInput options;
    if (Gdiplus::GdiplusStartup(&gdiplus, &options, nullptr) != Gdiplus::Ok) return false;
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"VitraDockArt";
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    overlay = CreateWindowExW(WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW |
        WS_EX_TRANSPARENT | WS_EX_NOACTIVATE, wc.lpszClassName, L"", WS_POPUP,
        0, 0, 1, 1, nullptr, nullptr, wc.hInstance, nullptr);
    dc = CreateCompatibleDC(nullptr);
    if (!overlay || !dc || !menu.create(input)) return false;
    taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    notify(NIM_ADD);
    return true;
}

bool Bar::protect(DWORD affinity)
{
    bool a = SetWindowDisplayAffinity(overlay, affinity) != FALSE;
    // Some compositors require affinity to be set before the first
    // UpdateLayeredWindow. Reset only the icon surface, before capture starts.
    DWORD mode{};
    if (affinity && (!a || !GetWindowDisplayAffinity(overlay, &mode) || mode != affinity)) {
        auto style = GetWindowLongPtrW(overlay, GWL_EXSTYLE);
        SetWindowLongPtrW(overlay, GWL_EXSTYLE, style & ~WS_EX_LAYERED);
        SetWindowLongPtrW(overlay, GWL_EXSTYLE, style);
        a = SetWindowDisplayAffinity(overlay, affinity) != FALSE;
        if (!show()) return false;
    }
    const bool b = SetWindowDisplayAffinity(menu.window, affinity) != FALSE;
    return a && b;
}

bool Bar::excluded() const
{
    DWORD mode{};
    return GetWindowDisplayAffinity(overlay, &mode) && mode == WDA_EXCLUDEFROMCAPTURE &&
           GetWindowDisplayAffinity(menu.window, &mode) && mode == WDA_EXCLUDEFROMCAPTURE;
}

void Bar::scan()
{
    nextScan = GetTickCount64() + 1000;
    auto windows = catalog.scan();
    VgDockInventory next{sizeof(VgDockInventory), VG_DOCK_VERSION};
    for (const auto& window : windows) {
        if (next.count == ARRAYSIZE(next.windows)) break;
        auto& item = next.windows[next.count++];
        item.app = window.app;
        item.token = window.token;
        item.active = window.active;
        size_t length = std::min<size_t>(63, window.label.size());
        if (length && IS_HIGH_SURROGATE(window.label[length - 1])) --length;
        std::memcpy(item.label, window.label.data(), length * sizeof(wchar_t));
    }
    if (last.count == next.count &&
        !std::memcmp(last.windows, next.windows, next.count * sizeof(VgDockWindow))) return;
    next.revision = last.revision + 1;
    last = next;
    host.inventory(next);
}

bool Bar::sync(bool poll)
{
    if (art.pressed >= 0 || IsWindowVisible(menu.window)) return false;
    if (poll) {
        const auto now = GetTickCount64();
        if (until && now >= until) {
            art.message.clear();
            until = 0;
            draw();
        }
        if (now >= nextScan) scan();
    }
    const auto next = host.takeScene();
    if (!next) return false;
    if (next->reserved == VG_DOCK_ROLLBACK) notice(L"固定列表未保存，已保留原顺序");
    if (scene.count == next->count &&
        !std::memcmp(scene.items, next->items, scene.count * sizeof(VgDockItem))) return false;
    scene = *next;
    return true;
}

void Bar::layout(Geometry& g, RECT work, float scale)
{
    menu.close();
    const int available = work.right - work.left;
    const float oldDpi = dpi;
    dpi = std::min({scale > 0 ? scale : 1.f, available / 154.f, (work.bottom - work.top) / 154.f});
    slots = std::clamp(int((available / dpi - 116) / 62), 1, 40);
    start = std::min(start, int(scene.count) - 1) / slots * slots;
    const int n = std::min(slots, int(scene.count) - start);
    std::vector<Tile> tiles;
    for (auto it = icons.begin(); it != icons.end();) {
        if (oldDpi != dpi || std::none_of(scene.items + start, scene.items + start + n,
                [&](auto& item) { return it->first == item.app; })) {
            if (it->second) DestroyIcon(it->second);
            it = icons.erase(it);
        } else ++it;
    }
    bool keep = n == count() && oldDpi == dpi;
    for (int i = 0; i < n; ++i) {
        const auto& item = scene.items[start + i];
        HICON icon{};
        if (item.app >= 256) {
            auto [it, inserted] = icons.try_emplace(item.app);
            if (inserted) it->second = catalog.icon(item.app, std::lround(60 * dpi));
            icon = it->second;
        }
        wchar_t label[64]{};
        std::memcpy(label, item.label, sizeof(item.label));
        tiles.push_back({item.app, label, item.count, (item.flags & 2) != 0, icon});
        keep = keep && art.tiles[i].app == item.app;
    }
    art.tiles = std::move(tiles);
    if (!keep) {
        art.emphasis.assign(n + 1, 0);
        art.hovered = art.pressed = -1;
        art.focused = std::min(art.focused, n);
    }
    const auto w = std::lround((92 + 62 * n) * dpi);
    const auto x = work.left + (available - w) / 2;
    const auto y = work.bottom - std::lround(12 * dpi);
    g.area = work;
    g.dock = true;
    g.scale = dpi;
    g.radiusDip = 27;
    g.panel = {x, y - std::lround(80 * dpi), x + w, y};
}

bool Bar::draw()
{
    RECT rect{};
    if (!GetWindowRect(input, &rect) || !IsWindowVisible(input) || IsIconic(input)) return false;
    const SIZE next{rect.right - rect.left, std::lround(154 * dpi)};
    if (!bitmap || next.cx != size.cx || next.cy != size.cy) {
        BITMAPINFO info{};
        auto& h = info.bmiHeader;
        h.biSize = sizeof(h);
        h.biWidth = next.cx;
        h.biHeight = -next.cy;
        h.biPlanes = 1;
        h.biBitCount = 32;
        void* bits{};
        auto dib = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!dib) return false;
        auto old = SelectObject(dc, dib);
        if (!old) { DeleteObject(dib); return false; }
        if (!original) original = old;
        if (bitmap) DeleteObject(bitmap);
        pixels = bits;
        bitmap = dib;
        size = next;
    }
    std::memset(pixels, 0, size_t(size.cx) * size.cy * 4);
    const int from = art.pressed, to = art.hovered;
    if (from >= 0 && from < count() && to >= 0 && to < count() && from != to &&
        pinned(art.tiles[from].app) && pinned(art.tiles[to].app)) {
        // Preview without changing the IDs used by the drop or by cancellation.
        auto preview = art;
        auto moving = std::move(preview.tiles[from]);
        preview.tiles.erase(preview.tiles.begin() + from);
        preview.tiles.insert(preview.tiles.begin() + to, std::move(moving));
        preview.pressed = to;
        paintArt(pixels, size.cx, size.cy, dpi, preview);
    } else paintArt(pixels, size.cx, size.cy, dpi, art);
    POINT at{rect.left, rect.bottom - size.cy}, zero{};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    return UpdateLayeredWindow(overlay, nullptr, &at, &size, dc, &zero, 0, &blend, ULW_ALPHA) != FALSE;
}

bool Bar::show()
{
    return draw() && SetWindowPos(overlay, HWND_TOPMOST, 0, 0, 0, 0,
        SWP_SHOWWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void Bar::hide()
{
    KillTimer(input, motion);
    animating = false;
    menu.close();
    art.hovered = art.focused = art.pressed = -1;
    std::fill(art.emphasis.begin(), art.emphasis.end(), 0.f);
    ShowWindow(overlay, SW_HIDE);
}

void Bar::notice(const wchar_t* text)
{
    art.message = text;
    until = GetTickCount64() + 2400;
    draw();
}

void Bar::status(bool live, bool frost, const wchar_t* message)
{
    art.live = live;
    art.frost = frost;
    if (message) notice(message);
    else {
        art.message.clear();
        until = 0;
        draw();
    }
}

int Bar::hit(LPARAM l) const
{
    const float x = GET_X_LPARAM(l) / dpi, y = GET_Y_LPARAM(l) / dpi;
    if (x < 10 || x > 82 + 62 * count() || y < 0 || y >= 78) return -1;
    return std::clamp(int((x - 16) / 62), 0, count());
}

void Bar::animate()
{
    const auto now = GetTickCount64();
    const float step = reduced ? 1.f : 1.f - std::exp(-float(now - frame) / 48.f);
    frame = now;
    bool moving = false;
    const int hot = art.hovered >= 0 ? art.hovered : art.focused;
    for (int i = 0; i < int(art.emphasis.size()); ++i) {
        const int dist = std::abs(i - hot);
        const float goal = hot < 0 ? 0.f : dist == 0 ? 1.f : dist == 1 ? 0.22f : 0.f;
        auto& value = art.emphasis[i];
        value += (goal - value) * step;
        if (std::abs(value - goal) < .01f) value = goal;
        else moving = true;
    }
    draw();
    if (!moving && animating) {
        KillTimer(input, motion);
        animating = false;
    }
}

void Bar::target(int hover, int focus)
{
    if (art.hovered == hover && art.focused == focus) return;
    art.hovered = hover;
    art.focused = focus;
    BOOL enabled{};
    reduced = !SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) || !enabled;
    if (!animating && !reduced) {
        frame = GetTickCount64();
        animating = SetTimer(input, motion, 15, nullptr) != 0;
        if (!animating) reduced = true;
    }
    animate();
}

bool Bar::pinned(uint64_t app) const
{
    for (uint32_t i = 0; i < scene.count; ++i)
        if (scene.items[i].app == app) return (scene.items[i].flags & 1) != 0;
    return false;
}

void Bar::edit(uint32_t code)
{
    if (code < 0x200 && pinned(code - 0x100) &&
        std::count_if(scene.items, scene.items + scene.count, [](auto& i) { return i.flags & 1; }) == 1) {
        notice(L"至少保留一个固定应用");
        return;
    }
    if (!host.edit(code)) notice(L"暂时无法更改固定列表");
}

void Bar::page(int direction)
{
    int next = start + direction * slots;
    if (next < 0 || next >= int(scene.count) || art.pressed >= 0) return;
    start = next;
    PostMessageW(input, relayout, 0, 0);
}

void Bar::popup(std::vector<Row> rows, int index)
{
    RECT rect{};
    GetWindowRect(input, &rect);
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(MonitorFromWindow(input, MONITOR_DEFAULTTOPRIMARY), &info)) return;
    const auto x = index == count() ? rect.right - std::lround(40 * dpi) :
                                       rect.left + std::lround((47 + index * 62) * dpi);
    menu.anchor = index;
    target(-1, -1);
    menu.show(std::move(rows), x, rect.top - std::lround(16 * dpi), info.rcWork, dpi);
}

void Bar::settings()
{
    std::vector<Row> rows;
    if (start > 0) rows.push_back({L"上一页", Action::Previous});
    if (start + count() < int(scene.count)) rows.push_back({L"下一页", Action::More});
    rows.push_back({L"固定应用…", Action::Apps});
    rows.push_back({L"清透玻璃     1", Action::Clear});
    rows.push_back({L"磨砂玻璃     2", Action::Frost});
    rows.push_back({L"纯色 · 停止采集     3", Action::Pause});
    rows.push_back({L"聚焦 Dock", Action::Focus});
    rows.push_back({L"退出 Vitra Dock", Action::Quit});
    popup(std::move(rows), count());
}

void Bar::perform(Row row)
{
    switch (row.action) {
    case Action::Window:
        if (!catalog.activate(row.value)) notice(L"无法切换，窗口可能已关闭");
        nextScan = 0;
        break;
    case Action::New:
        if (!catalog.launch(row.value)) notice(L"无法启动，请检查是否已安装");
        nextScan = 0;
        break;
    case Action::Pin: edit(0x100 + uint32_t(row.value)); break;
    case Action::Apps: {
        std::vector<Row> rows;
        for (uint64_t i = 1; i <= ARRAYSIZE(apps); ++i)
            rows.push_back({std::wstring(pinned(i) ? L"✓  " : L"＋  ") + apps[i - 1], Action::Pin, i});
        popup(std::move(rows), count());
        break;
    }
    case Action::Clear: PostMessageW(input, WM_KEYDOWN, '1', 0); break;
    case Action::Frost: PostMessageW(input, WM_KEYDOWN, '2', 0); break;
    case Action::Pause: PostMessageW(input, WM_KEYDOWN, '3', 0); break;
    case Action::Quit: PostMessageW(input, WM_CLOSE, 0, 0); break;
    case Action::Focus:
        SetForegroundWindow(input);
        SetFocus(input);
        target(-1, 0);
        break;
    case Action::More: page(1); break;
    case Action::Previous: page(-1); break;
    }
}

void Bar::choose(int index, bool context)
{
    if (index < 0 || index >= count()) { settings(); return; }
    const auto app = art.tiles[index].app;
    std::vector<Row> rows;
    for (auto& window : catalog.scan()) {
        if (window.app == app) rows.push_back({std::move(window.title), Action::Window, window.token});
    }
    if (!context && rows.size() == 1) return perform(rows.front());
    if (app <= ARRAYSIZE(apps)) {
        if (!context && rows.empty()) return perform({L"", Action::New, app});
        if (context) {
            rows.push_back({L"启动应用", Action::New, app});
            rows.push_back({pinned(app) ? L"取消固定" : L"固定到 Dock", Action::Pin, app});
        }
    }
    if (rows.empty()) notice(L"窗口已关闭");
    else popup(std::move(rows), index);
}

std::optional<LRESULT> Bar::handle(UINT msg, WPARAM w, LPARAM l)
{
    if (msg && msg == taskbarCreated) { notify(NIM_ADD); return 0; }
    switch (msg) {
    case WM_ACTIVATE:
        // The standalone overlay has no owner. Activation of the input HWND
        // can move its solid fill above the icons, including on menu dismissal.
        if (LOWORD(w) != WA_INACTIVE) PostMessageW(input, raiseIcons, 0, 0);
        break;
    case raiseIcons:
        if (IsWindowVisible(overlay) && !IsWindowVisible(menu.window))
            SetWindowPos(overlay, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        return 0;
    case WM_DESTROY:
        if (tray) notify(NIM_DELETE);
        break;
    case WM_TIMER:
        if (w == motion) { if (animating) animate(); return 0; }
        break;
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, input, 0};
        TrackMouseEvent(&track);
        target(hit(l), -1);
        return 0;
    }
    case WM_MOUSELEAVE: target(-1, art.focused); return 0;
    case WM_LBUTTONDBLCLK: return 0;
    case WM_LBUTTONDOWN:
        SetFocus(input);
        SetCapture(input);
        art.pressed = hit(l);
        draw();
        return 0;
    case WM_LBUTTONUP: {
        const int from = art.pressed, to = hit(l);
        art.pressed = -1;
        if (GetCapture() == input) ReleaseCapture();
        draw();
        if (from < 0 || to < 0) return 0;
        if (from == to) choose(to, false);
        else if (from < count() && to < count()) {
            const auto a = art.tiles[from].app, b = art.tiles[to].app;
            if (pinned(a) && pinned(b)) edit(0x200 + uint32_t((a << 4) | b));
        }
        return 0;
    }
    case WM_CAPTURECHANGED: case WM_CANCELMODE:
        if (art.pressed >= 0) {
            art.pressed = -1;
            if (GetCapture() == input) ReleaseCapture();
            draw();
        }
        return 0;
    case WM_RBUTTONUP: choose(hit(l), true); return 0;
    case WM_MOUSEWHEEL: page(GET_WHEEL_DELTA_WPARAM(w) < 0 ? 1 : -1); return 0;
    case WM_KILLFOCUS: target(art.hovered, -1); break;
    case WM_KEYDOWN: {
        if (w >= '1' && w <= '3') break;
        const int i = art.focused >= 0 ? art.focused : art.hovered;
        const bool repeat = (l & (1LL << 30)) != 0;
        if (w == VK_LEFT || w == VK_RIGHT || w == VK_TAB) {
            const bool back = w == VK_LEFT || (w == VK_TAB && GetKeyState(VK_SHIFT) < 0);
            target(-1, i < 0 ? (back ? count() : 0) : (i + count() + (back ? 0 : 2)) % (count() + 1));
        } else if (w == VK_HOME || w == VK_END) target(-1, w == VK_HOME ? 0 : count());
        else if (w == VK_NEXT || w == VK_PRIOR) page(w == VK_NEXT ? 1 : -1);
        else if (w == VK_ESCAPE) { target(-1, -1); SetFocus(nullptr); }
        else if (!repeat && (w == VK_RETURN || w == VK_SPACE || w == VK_APPS || w == VK_UP))
            choose(i, w == VK_APPS || w == VK_UP);
        return 0;
    }
    case Menu::dismissed: target(-1, std::min(menu.anchor, count())); return 0;
    case Menu::selected: perform(menu.chosen); return 0;
    case trayMessage:
        if (l == WM_RBUTTONUP) settings();
        if (l == WM_LBUTTONUP) perform({L"", Action::Focus});
        return 0;
    }
    return {};
}

} // namespace vitra::dock
