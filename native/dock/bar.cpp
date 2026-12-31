#include "bar.h"
#include "identity.h"
#include "layout.h"

#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>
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
constexpr UINT indexReady = WM_APP + 37;
constexpr const wchar_t* apps[] = {
    L"文件资源管理器", L"Microsoft Edge", L"记事本", L"计算器", L"画图", L"设置", L"终端", L"任务管理器"
};

template<size_t N> std::wstring readText(const uint16_t (&field)[N])
{
    return std::wstring(field, std::find(field, field + N, 0));
}

template<size_t N> bool copyText(uint16_t (&field)[N], const std::wstring& text)
{
    if (text.size() >= N || text.find(L'\0') != std::wstring::npos) return false;
    std::copy(text.begin(), text.end(), field);
    return true;
}
}

Bar::~Bar()
{
    stopping = true;
    if (indexer.joinable()) indexer.join();
    if (tray) notify(NIM_DELETE);
    if (menu.window) DestroyWindow(menu.window);
    if (IsWindow(overlay)) DestroyWindow(overlay);
    if (original) SelectObject(dc, original);
    if (bitmap) DeleteObject(bitmap);
    if (dc) DeleteDC(dc);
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
    bindPins();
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
    icons.start(input);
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

bool Bar::refreshIcons()
{
    std::vector<IconSource> sources;
    for (const auto& tile : art.tiles) {
        if (tile.app < 16) continue;
        size_t added = 0;
        for (const auto& source : catalog.iconSources(tile.app)) {
            DWORD owner{};
            if (source.file.empty() &&
                (!GetWindowThreadProcessId(source.hwnd, &owner) || owner != source.pid)) continue;
            sources.push_back(source);
            if (++added == IconCache::sourcesPerApp) break;
        }
    }
    icons.update(sources, std::lround(60 * dpi), GetTickCount64());
    bool changed = false;
    for (auto& tile : art.tiles) {
        if (tile.app < 16) continue;
        auto image = icons.find(tile.app);
        if (tile.icon.Data() != image.Data()) {
            tile.icon = std::move(image);
            changed = true;
        }
    }
    return changed;
}

void Bar::scan()
{
    nextScan = GetTickCount64() + 1000;
    auto windows = catalog.scan();
    // A group can keep its ID and count when its representative HWND changes.
    if (refreshIcons()) draw();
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

void Bar::bindPins()
{
    std::map<uint64_t, Launch> next;
    for (uint32_t i = 0; i < scene.count; ++i) {
        const auto id = scene.items[i].app;
        if (id < 16 || id > 55) continue;
        VgDockPin data{};
        if (host.readPin(id, data) != VG_OK) continue;
        next.emplace(id, Launch{readText(data.label), readText(data.source), readText(data.target),
                                readText(data.args), readText(data.workdir), readText(data.model)});
    }
    if (catalog.bind(next)) nextScan = 0;
    pins = std::move(next);
}

bool Bar::sync(bool poll)
{
    if (dialog || art.pressed >= 0 || IsWindowVisible(menu.window)) return false;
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
    if (next->reserved == VG_DOCK_ROLLBACK) {
        adding = 0;
        notice(L"固定列表未保存，已还原");
    }
    if (scene.count == next->count &&
        !std::memcmp(scene.items, next->items, scene.count * sizeof(VgDockItem))) return false;
    scene = *next;
    bindPins();
    if (adding && pinned(adding)) {
        for (uint32_t i = 0; i < scene.count; ++i)
            if (scene.items[i].app == adding) start = int(i);
        adding = 0;
    }
    return true;
}

void Bar::layout(Geometry& g, RECT work, float scale)
{
    menu.close();
    const float oldDpi = dpi;
    const auto placement = layout::place(work, scale, int(scene.count), start);
    dpi = placement.dpi;
    slots = placement.slots;
    start = placement.start;
    const int n = placement.count;
    std::vector<Tile> tiles;
    bool keep = n == count() && oldDpi == dpi;
    for (int i = 0; i < n; ++i) {
        const auto& item = scene.items[start + i];
        wchar_t label[64]{};
        std::memcpy(label, item.label, sizeof(item.label));
        tiles.push_back({item.app, label, item.count, (item.flags & 2) != 0});
        keep = keep && art.tiles[i].app == item.app;
    }
    art.tiles = std::move(tiles);
    refreshIcons();
    if (!keep) {
        art.emphasis.assign(n + 1, 0);
        art.hovered = art.pressed = -1;
        art.focused = std::min(art.focused, n);
    }
    g.area = work;
    g.dock = true;
    g.scale = dpi;
    g.radiusDip = 27;
    g.panel = placement.panel;
}

bool Bar::draw()
{
    RECT rect{};
    if (!GetWindowRect(input, &rect) || !IsWindowVisible(input) || IsIconic(input)) return false;
    const SIZE next{rect.right - rect.left, layout::overlayHeight(dpi)};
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
    icons.update({}, 1, GetTickCount64());
    for (auto& tile : art.tiles) tile.icon = {};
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
    return layout::hit({GET_X_LPARAM(l), GET_Y_LPARAM(l)}, count(), dpi);
}

void Bar::animate()
{
    const auto now = GetTickCount64();
    const int hot = art.hovered >= 0 ? art.hovered : art.focused;
    const bool moving = layout::advance(art.emphasis, hot, double(now - frame), reduced);
    frame = now;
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
    const int next = layout::pageStart(start, slots, int(scene.count), direction);
    if (next == start || art.pressed >= 0) return;
    start = next;
    PostMessageW(input, relayout, 0, 0);
}

void Bar::popup(std::vector<Row> rows, int index)
{
    listing = false;
    RECT rect{};
    GetWindowRect(input, &rect);
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(MonitorFromWindow(input, MONITOR_DEFAULTTOPRIMARY), &info)) return;
    const auto anchor = layout::menuAnchor(rect, index, count(), dpi);
    menu.anchor = index;
    target(-1, -1);
    menu.show(std::move(rows), anchor.x, anchor.y, info.rcWork, dpi);
}

void Bar::settings()
{
    std::vector<Row> rows;
    if (start > 0) rows.push_back({L"上一页", Action::Previous});
    if (start + count() < int(scene.count)) rows.push_back({L"下一页", Action::More});
    rows.push_back({L"固定应用…", Action::Apps});
    rows.push_back({L"添加程序或快捷方式…", Action::Browse});
    rows.push_back({L"清透玻璃     1", Action::Clear});
    rows.push_back({L"磨砂玻璃     2", Action::Frost});
    rows.push_back({L"纯色 · 停止采集     3", Action::Pause});
    rows.push_back({L"聚焦 Dock", Action::Focus});
    rows.push_back({L"退出 Vitra Dock", Action::Quit});
    popup(std::move(rows), count());
}

void Bar::appList()
{
    std::vector<Row> rows;
    if (!indexer.joinable()) {
        indexed = false;
        indexer = std::thread([this] {
            const auto hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            if (SUCCEEDED(hr)) {
                try { entries = indexApps(stopping); }
                catch (...) { entries.clear(); }
                CoUninitialize();
            }
            indexed = true;
            if (!stopping) PostMessageW(input, indexReady, 0, 0);
        });
    }
    if (!indexed) {
        rows.push_back({L"正在读取应用列表…", Action::Index});
        rows.push_back({L"选择程序或快捷方式…", Action::Browse});
    } else {
        rows.push_back({L"选择程序或快捷方式…", Action::Browse});
        rows.push_back({L"刷新应用列表", Action::Refresh});
        for (size_t i = 0; i < entries.size(); ++i)
            rows.push_back({entries[i].label, Action::Select, i});
    }
    popup(std::move(rows), count());
    listing = true;
}

void Bar::browse()
{
    using Microsoft::WRL::ComPtr;
    ComPtr<IFileOpenDialog> picker;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(picker.GetAddressOf())))) {
        notice(L"无法打开文件选择器");
        return;
    }
    const COMDLG_FILTERSPEC filter{L"程序和快捷方式", L"*.exe;*.lnk"};
    picker->SetTitle(L"选择要固定到 Vitra Dock 的应用");
    if (FAILED(picker->SetFileTypes(1, &filter)) ||
        FAILED(picker->SetOptions(FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST |
                                  FOS_NODEREFERENCELINKS | FOS_NOCHANGEDIR | FOS_DONTADDTORECENT))) {
        notice(L"无法设置文件选择器");
        return;
    }
    dialog = true;
    const auto hr = picker->Show(input);
    dialog = false;
    if (FAILED(hr) || stopping || !IsWindowVisible(input)) return;
    ComPtr<IShellItem> item;
    PWSTR path{};
    if (SUCCEEDED(picker->GetResult(&item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
        const std::wstring source(path);
        CoTaskMemFree(path);
        addPin(source);
    }
}

void Bar::addPin(const std::wstring& source)
{
    if (adding) { notice(L"正在保存，请稍后重试"); return; }
    auto app = source.starts_with(L"shell:AppsFolder\\") ? packagedLaunch(source) : resolveLaunch(source);
    if (!app) { notice(L"无法解析，请选择本地程序或有效快捷方式"); return; }
    for (const auto& [_, pin] : pins) {
        if (sameLaunch(pin, *app)) { notice(L"该应用已固定"); return; }
        if (identity::same(pin.source, app->source)) { notice(L"快捷方式已改变，请先取消固定"); return; }
    }
    const auto builtin = catalog.builtin(*app);
    if (builtin && pinned(builtin)) { notice(L"该应用已固定"); return; }
    if (std::count_if(scene.items, scene.items + scene.count, [](auto& i) { return i.flags & 1; }) >= 40) {
        notice(L"已固定 40 个应用");
        return;
    }
    VgDockPin data{};
    data.app = 16;
    while (data.app <= 55 && pinned(data.app)) ++data.app;
    if (data.app > 55 || !copyText(data.label, app->label) || !copyText(data.source, app->source) ||
        !copyText(data.target, app->target) || !copyText(data.args, app->args) ||
        !copyText(data.workdir, app->workdir) || !copyText(data.model, app->model)) {
        notice(L"应用信息超出支持范围");
        return;
    }
    std::wstring review = L"将「" + app->label + L"」固定到 Dock？\n\n";
    if (app->target.empty()) review += L"应用 ID　" + app->model;
    else {
        review += L"程序　" + app->target;
        if (app->source != app->target) review += L"\n来源　" + app->source;
        if (!app->args.empty()) review += L"\n参数　" + app->args;
        if (!app->workdir.empty()) review += L"\n工作目录　" + app->workdir;
    }
    review += L"\n\n请核对来源和启动参数。固定时不会启动应用。";
    dialog = true;
    const auto result = MessageBoxW(input, review.c_str(), L"固定到 Vitra Dock",
                                    MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION | MB_TOPMOST);
    dialog = false;
    if (result != IDYES || stopping || !IsWindowVisible(input)) return;
    if (builtin) { edit(0x100 + uint32_t(builtin)); return; }
    if (host.propose(data)) adding = data.app;
    else notice(L"暂时无法固定应用");
}

void Bar::perform(Row row)
{
    switch (row.action) {
    case Action::Window:
        if (!catalog.activate(row.value)) notice(L"无法切换，窗口可能已关闭");
        nextScan = 0;
        break;
    case Action::New:
        if (!catalog.launch(row.value)) notice(L"目标失效或已更改，请重新固定");
        nextScan = 0;
        break;
    case Action::Pin: edit(0x100 + uint32_t(row.value)); break;
    case Action::Apps: {
        std::vector<Row> rows{{L"从已安装应用添加…", Action::Index}, {L"选择程序或快捷方式…", Action::Browse}};
        for (uint64_t i = 1; i <= ARRAYSIZE(apps); ++i)
            rows.push_back({std::wstring(pinned(i) ? L"✓  " : L"＋  ") + apps[i - 1], Action::Pin, i});
        for (const auto& [id, app] : pins)
            rows.push_back({L"✓  " + app.label, Action::Pin, id});
        popup(std::move(rows), count());
        break;
    }
    case Action::Browse: browse(); break;
    case Action::Index: appList(); break;
    case Action::Refresh:
        if (indexed && indexer.joinable()) { indexer.join(); entries.clear(); }
        appList();
        break;
    case Action::Select:
        if (indexed && row.value < entries.size()) addPin(entries[size_t(row.value)].source);
        break;
    case Action::Running: addPin(catalog.pinSource(row.value)); break;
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
    if (app <= ARRAYSIZE(apps) || pins.contains(app)) {
        if (!context && rows.empty()) return perform({L"", Action::New, app});
        if (context) {
            rows.push_back({L"启动应用", Action::New, app});
            rows.push_back({pinned(app) ? L"取消固定" : L"固定到 Dock", Action::Pin, app});
        }
    } else if (context && !rows.empty()) rows.push_back({L"固定到 Dock…", Action::Running, app});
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
        stopping = true;
        icons.stop();
        if (tray) notify(NIM_DELETE);
        break;
    case IconCache::ready:
        if (IsWindowVisible(input) && !IsIconic(input) && refreshIcons()) draw();
        return 0;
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
            if (pinned(a) && pinned(b)) edit(0x10000 + uint32_t((a << 8) | b));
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
    case indexReady:
        if (indexed && listing && IsWindowVisible(menu.window)) appList();
        return 0;
    case Menu::selected:
        listing = false;
        if (!dialog && !stopping) perform(menu.chosen);
        return 0;
    case trayMessage:
        if (l == WM_RBUTTONUP) settings();
        if (l == WM_LBUTTONUP) perform({L"", Action::Focus});
        return 0;
    }
    return {};
}

} // namespace vitra::dock
