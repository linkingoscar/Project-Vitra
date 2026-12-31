// Private fixtures only. The owner consumes the choice without ever
// touching the user's profile, indexing installed apps or executing a target.
#include "launcher.h"
#include "visuals.h"
#include "vitra_preferences.h"
#include "e13/l/listing.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <cstdio>

namespace {
namespace fs = std::filesystem;
using namespace vitra::dock;

// Exercise two native instances against the exact same opaque version.
// Rust tests exercise the production writer, lock and staged file replacement.
fs::path fixtureFile;
int32_t __cdecl writeFixture(uint32_t kind, const uint8_t* before, uint32_t beforeLen,
                            const uint8_t* after, uint32_t afterLen)
{
    if (kind != VG_LAUNCHER || !after || !afterLen || fixtureFile.empty()) return 0;
    if (fs::exists(fixtureFile)) {
        std::ifstream file(fixtureFile, std::ios::binary);
        using It = std::istreambuf_iterator<char>;
        const std::vector<uint8_t> latest(It{file}, It{});
        if (!before || !beforeLen || beforeLen != latest.size() ||
            !std::equal(latest.begin(), latest.end(), before)) return 0;
    } else if (beforeLen) return 0;
    std::ofstream file(fixtureFile, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(after), afterLen);
    file.close();
    return file.good();
}

void require(bool ok, const char* reason)
{
    if (!ok) throw std::runtime_error(reason);
}

struct Fixture {
    fs::path root;
    Fixture()
    {
        root = fs::temp_directory_path() / (L"vitra-launcher-" + std::to_wstring(GetCurrentProcessId()) +
                                            L"-" + std::to_wstring(GetTickCount64()));
        require(fs::create_directory(root), "private fixture");
        fixtureFile = root / L"launcher.v1";
        vg_register_preferences(writeFixture);
    }
    ~Fixture()
    {
        vg_register_preferences(nullptr);
        std::error_code ec;
        for (const auto file : {L"visible.txt", L"secret.txt", L"notepad.png", L"data.cmd", L"child", L"launcher.v1"})
            fs::remove(root / file, ec);
        fs::remove(root, ec);
    }
};

void models(const fs::path& root)
{
    constexpr launcher::Grid grid{6, 4};
    require(grid.pages(0) == 0 && grid.pages(24) == 1 && grid.pages(25) == 2, "grid pages");
    require(grid.move(5, 31, 1, 0) == 24 && grid.move(24, 31, -1, 0) == 5 &&
            grid.move(30, 31, 0, 1) == 30 && grid.move(0, 0, 1, 0) == -1, "bounded page navigation");
    const std::vector<AppEntry> apps{{L"My Editor", L"a"}, {L"Editor", L"b"}, {L"记事本", L"c"}};
    require(launcher::matches(apps, L"  eDIT ") == std::vector<size_t>{1, 0}, "prefix before substring");
    require(launcher::matches(apps, L"记事") == std::vector<size_t>{2} &&
            launcher::matches(apps, L"a.exe --test").empty(), "local labels only");
    using namespace launcher;
    const std::vector<AppEntry> names{{L"WX tool", L"a"}, {L"微信", L"b"}, {L"wx", L"c"},
                                      {L"my wx", L"d"}, {L"WX", L"e"}};
    const std::vector<size_t> fallback{2, 4, 0, 3};
    require(matches(names, L"wx") == fallback, "NLS exact before prefixes, stable ties");
    const auto rank = [](uint64_t catalog, uint64_t query, std::wstring_view text, std::wstring_view locale,
                         std::span<const Candidate> entries) -> std::optional<Batch> {
        require(catalog == 11 && text == L"wx" && !locale.empty() && entries.size() == 5 &&
                entries[0].local == Local::Prefix && entries[1].label == L"微信" &&
                entries[1].local == Local::Miss && entries[2].local == Local::Exact &&
                entries[3].local == Local::Contains, "one complete NLS snapshot");
        Batch reply{catalog, query, {{2, Reason::Exact}, {4, Reason::Exact}, {0, Reason::Prefix},
                                     {1, Reason::Alias}, {3, Reason::Contains}}};
        if (query == 2) ++reply.catalog;
        if (query == 3) --reply.query;
        if (query == 4) reply.hits[3].index = entries.size();
        if (query == 5) reply.hits[3].index = 0;
        if (query == 6) std::swap(reply.hits[0], reply.hits[1]);
        if (query == 7) reply.hits.pop_back();
        if (query == 8) return {};
        return reply;
    };
    require(matches(names, L" wx ", rank, 11, 1) == std::vector<size_t>{2, 4, 0, 1, 3}, "batch order");
    for (uint64_t q = 2; q <= 8; ++q)
        require(matches(names, L"wx", rank, 11, q) == fallback, "bad batch falls back atomically");

    fs::create_directory(root / L"child");
    std::ofstream(root / L"visible.txt") << "fixture";
    std::ofstream(root / L"secret.txt") << "hidden";
    require(SetFileAttributesW((root / L"secret.txt").c_str(), FILE_ATTRIBUTE_HIDDEN) != FALSE, "hidden fixture");
    const auto items = folderEntries(root.native());
    require(items && items->folders.size() == 1 && items->files.size() == 1 &&
            items->files.front().label == L"visible.txt", "one level, no hidden files");
    require(!folderEntries(L"\\\\example.invalid\\share") && !folderEntries(L"C:\\"), "reject shares and roots");

    launcher::Library profile;
    require(!profile.remember(L"ignored") && profile.recent.empty(), "tracking is opt in");
    require(profile.addFolder(root.native()) && !profile.addFolder(root.native()) &&
            !profile.addFolder(L"\\\\example.invalid\\share"), "local folder deduplication");
    profile.pictures = root.native();
    require(profile.save(root), "save profile without history");
    auto decoded = launcher::Library::load(root);
    require(decoded && !decoded->tracking && decoded->folders == profile.folders &&
            decoded->pictures == profile.pictures && decoded->recent.empty(), "private stacks round trip");
    profile.tracking = true;
    for (int i = 0; i < 30; ++i) profile.remember(L"Test-" + std::to_wstring(i));
    require(profile.remember(L"TEST-26") && profile.recent.size() == launcher::Library::maxRecent &&
            profile.recent.front() == L"TEST-26" && profile.recent.back() == L"Test-14", "bounded MRU");
    require(profile.save(root), "save history");
    decoded = launcher::Library::load(root);
    require(decoded && decoded->tracking && decoded->recent == profile.recent, "history persisted");
    profile.tracking = false;
    require(!profile.save(root), "tracking disabled cannot retain history");
    profile.recent.clear();
    require(profile.save(root), "clear history");
    require(decoded->remember(L"must-not-persist") && !decoded->save(root), "stale revision restored history");
    const auto old = profile.folders[0];
    const auto child = (root / L"child").native();
    auto candidate = profile;
    require(!candidate.replaceFolder(old, old) && !candidate.replaceFolder(old, L"C:\\") &&
            !candidate.replaceFolder(L"stale", child) && candidate.folders == profile.folders,
            "invalid root replacement changed library");
    require(decoded->replaceFolder(old, child) && !decoded->save(root), "stale root replacement");
    auto unchanged = Library::load(root);
    require(unchanged && unchanged->folders == profile.folders && !unchanged->tracking &&
            unchanged->recent.empty(), "root conflict restored history or changed scope");
    const auto good = root / L"launcher.v1.good";
    fs::rename(fixtureFile, good);
    std::ofstream(fixtureFile, std::ios::binary | std::ios::trunc) << "invalid";
    require(!launcher::Library::load(root) && !profile.save(root), "reject corrupted profile");
    fs::remove(fixtureFile);
    fs::rename(good, fixtureFile);
}

void pictures(const fs::path& root)
{
    IconPack pack;
    std::ofstream(root / L"data.cmd") << "should never run";
    require(!pack.load(root.native()), "only PNG files qualify");
    // A real PNG generated entirely in the CI sandbox.
    constexpr CLSID png{0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
    const auto file = root / L"notepad.png";
    {
        Gdiplus::Bitmap bitmap(32, 32, PixelFormat32bppARGB);
        {
            Gdiplus::Graphics canvas(&bitmap);
            canvas.Clear(Gdiplus::Color(255, 234, 76, 21));
        }
        require(bitmap.Save(file.c_str(), &png) == Gdiplus::Ok, "write test PNG");
    }
    require(pack.load(root.native()) && pack.size() == 1 && !pack.load(L"\\\\example.invalid\\share"), "pack index");
    IconSource source{3, 1, nullptr, 0};
    pack.decorate(source, L"记事本");
    const auto picture = loadDecoratedIcon(source, 32);
    require(source.style == IconSource::Style::Pack && picture.ByteSize() == 4096 &&
            picture.Data()[2048 + 16 * 4 + 2] == 234, "built-in icon override");
    std::ofstream(file, std::ios::binary | std::ios::trunc) << "not a PNG";
    require(loadDecoratedIcon(source, 32).Empty(), "reject wrong image type");
    require(pack.load({}) && !pack.size(), "reset icon pack");
    for (auto app : {L"Clock.exe", L"Calendar.exe"}) {
        IconSource dynamic{16, 7, nullptr, 0, app};
        pack.decorate(dynamic, L"");
        const auto icon = loadDecoratedIcon(dynamic, 48);
        require(dynamic.style != IconSource::Style::Application && icon.ByteSize() == 48 * 48 * 4 &&
            icon.Data()[(24 * 48 + 24) * 4 + 3], "dynamic glyph");
    }
}

void organize(Launcher& panel)
{
    std::vector<launcher::Placement> saved;
    bool locked{};
    require(panel.setLayout(launcher::Layout([&](std::span<const launcher::Placement> patch) {
        if (locked) return false;
        saved.assign(patch.begin(), patch.end());
        return true;
    })), "inject independent layout writer");
    std::vector<AppEntry> apps;
    for (int i = 0; i < 60; ++i)
        apps.push_back({L"工具" + std::to_wstring(i), L"fixture:" + std::to_wstring(i)});
    require(panel.show(Launcher::Page::Grid, 1.f, apps, false), "organized grid");
    const auto hwnd = panel.handle();
    const auto search = GetDlgItem(hwnd, 101);
    const auto key = [&](WPARAM w) { SendMessageW(search, WM_KEYDOWN, w, 0); };
    const auto button = [&](int id) { SendDlgItemMessageW(hwnd, id, BM_CLICK, 0, 0); };
    const auto first = [&] {
        wchar_t text[128]{};
        GetDlgItemTextW(hwnd, 110, text, ARRAYSIZE(text));
        return std::wstring(text);
    };
    button(103);
    key(VK_RIGHT);
    button(104);
    require(first() == L"新分组" && saved.size() == 1 && saved[0].tile.folder, "merge via controls");
    key(VK_F2);
    SetWindowTextW(search, L"工作");
    key(VK_RETURN);
    require(first() == L"工作" && saved[0].tile.name == L"工作", "rename inline");
    SetWindowTextW(search, L"工具0");
    require(first() == L"工具0", "search includes grouped apps");
    SetWindowTextW(search, L"");
    key(VK_RETURN);
    require(first() == L"工具1", "enter group without launching");
    locked = true;
    button(103);
    key(VK_NEXT);
    key(VK_RETURN);
    launcher::Layout restart([](auto) { return true; });
    require(panel.visible() && saved.size() == 1 && restart.refresh(apps) && restart.restore(saved) &&
            restart.tiles()[0].name == L"工作" && restart.entries(0)[0].label == L"工具1",
            "failed cross-page extraction changed last committed layout");
    locked = false;
    key(VK_PRIOR);
    key(VK_RETURN);
    button(103);
    key(VK_NEXT);
    key(VK_RETURN);
    require(IsWindowEnabled(GetDlgItem(hwnd, 105)) && !saved.empty() &&
            !saved.front().tile.folder, "extract across pages");
    button(104);
    key(VK_PRIOR);
    require(first() == L"工作" && saved.size() == 1 && saved[0].tile.folder, "undo extraction");
    locked = true;
    button(103);
    key(VK_RIGHT);
    key(VK_RETURN);
    require(first() == L"工作" && panel.visible(), "write failure must not publish draft");
    locked = false;
    button(104);
    button(104);
    require(first() == L"工具0" && saved.empty(), "undo rename and grouping");

    const auto from = GetDlgItem(hwnd, 110);
    const auto to = GetDlgItem(hwnd, 111);
    const auto wheelNext = [&] {
        SendMessageW(from, WM_MOUSEWHEEL, MAKEWPARAM(MK_LBUTTON, -WHEEL_DELTA), 0);
    };
    for (bool wheel : {true, false}) {
        SendMessageW(from, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(12, 12));
        require(GetCapture() == from, "tile press must capture");
        if (wheel) wheelNext();
        else SendMessageW(from, WM_KEYDOWN, VK_NEXT, 0);
        require(first() != L"工具0" && GetCapture() != from, "page change cancels pending click");
        SendMessageW(from, WM_LBUTTONUP, 0, MAKELPARAM(12, 12));
        require(panel.visible() && saved.empty(), "release must not launch or move the replacement");
        key(VK_PRIOR);
        require(first() == L"工具0", "return after cancelled click");
    }
    POINT pt{12, 12};
    MapWindowPoints(to, from, &pt, 1);
    SendMessageW(from, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(12, 12));
    SendMessageW(from, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(pt.x, pt.y));
    wheelNext();
    require(first() != L"工具0" && GetCapture() == from, "cross-page drag keeps capture");
    SendMessageW(from, WM_LBUTTONUP, 0, MAKELPARAM(pt.x, pt.y));
    require(panel.visible() && saved.size() == 1 && saved.front().tile.id == apps.front().source &&
            saved.front().position > 1, "cross-page drop moves the original source");
    key(VK_PRIOR);
    button(104);
    require(first() == L"工具0" && saved.empty(), "undo cross-page drop");

    SendMessageW(from, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(12, 12));
    SendMessageW(from, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(pt.x, pt.y));
    SendMessageW(from, WM_LBUTTONUP, 0, MAKELPARAM(pt.x, pt.y));
    require(first() == L"工具1" && saved.size() == 1 && panel.visible(), "drag reorder, no launch");
    panel.close();
    int writes = 0;
    require(panel.setLayout(launcher::Layout([&](auto) { ++writes; return true; }), 42,
        [](const AppEntry&) -> std::wstring_view { return L"示例分类"; }), "install complete catalog");
    require(panel.show(Launcher::Page::Grid, 1.f, apps, false), "preview grid");
    button(107);
    require(first() == L"示例分类" && !writes, "no writes during preview");
    key(VK_RETURN);
    key(VK_RETURN);
    require(first() == L"工具0" && panel.visible() && !writes, "preview drilldown launched");
    key(VK_ESCAPE);
    button(104);
    require(first() == L"工具0" && !writes, "preview cancellation");
    button(107);
    button(103);
    require(first() == L"示例分类" && writes == 1, "apply preview once");
    button(104);
    require(first() == L"工具0" && writes == 2, "undo entire classification");
    panel.close();
    require(panel.setLayout({}), "detach mock layout writer");
}

struct Owner {
    Launcher panel;
    std::optional<AppEntry> result;
    std::optional<AppEntry> icon;
    std::optional<launcher::SettingsPage> page;
    int requests{};
    bool invalid{};
    static LRESULT CALLBACK proc(HWND window, UINT msg, WPARAM w, LPARAM l)
    {
        if (msg == Launcher::settingsRequested) {
            auto owner = reinterpret_cast<Owner*>(GetWindowLongPtrW(window, GWLP_USERDATA));
            ++owner->requests;
            owner->page = owner->panel.takeSettings();
            owner->invalid |= w || l || owner->panel.visible() || !owner->page ||
                              owner->panel.takeSettings().has_value() || owner->panel.take().has_value();
            return 0;
        }
        if (msg == Launcher::selected || msg == Launcher::customizeIcon) {
            auto owner = reinterpret_cast<Owner*>(GetWindowLongPtrW(window, GWLP_USERDATA));
            (msg == Launcher::selected ? owner->result : owner->icon) = owner->panel.take();
            return 0;
        }
        return DefWindowProcW(window, msg, w, l);
    }
};

void settingControls(Owner& owner)
{
    static_assert(Launcher::settingsRequested == WM_APP + 75);
    using launcher::SettingsPage;
    auto& panel = owner.panel;
    const auto hwnd = panel.handle();
    const auto search = GetDlgItem(hwnd, 101);
    const auto button = [&](int id) { SendDlgItemMessageW(hwnd, id, BM_CLICK, 0, 0); };
    const auto press = [&](WPARAM w) { SendMessageW(search, WM_KEYDOWN, w, 0); };
    const std::vector<AppEntry> apps{{L"材质设置", launcher::builtin(1)}};
    require(panel.show(Launcher::Page::Search, 1.f, apps, true), "setting scope");
    SetWindowTextW(search, L"材质");
    button(103);
    SendMessageW(search, WM_IME_STARTCOMPOSITION, 0, 0);
    SetWindowTextW(search, L"Dock");
    panel.update(apps);
    press(VK_RETURN);
    button(110);
    SendMessageW(search, WM_IME_ENDCOMPOSITION, 0, 0);
    SendMessageW(search, WM_KEYDOWN, VK_RETURN, 1LL << 30);
    press(VK_F8);
    require(panel.visible() && !owner.requests && !owner.icon && !owner.result, "IME or customization routed");
    for (auto input : {L"ms-settings:display", L"C:\\Dock.exe", L"Dock --start", L"=1+1"}) {
        SetWindowTextW(search, input);
        press(VK_RETURN);
        button(110);
        require(panel.visible() && !owner.requests && !owner.result, "untrusted settings input");
    }
    SetWindowTextW(search, L"材质");
    const auto tile = GetDlgItem(hwnd, 110);
    SendMessageW(tile, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(10, 10));
    SetWindowTextW(search, L"DOCK");
    SendMessageW(tile, WM_LBUTTONUP, 0, MAKELPARAM(10, 10));
    require(panel.visible() && !owner.requests, "stale click routed a different settings page");
    press(VK_RETURN);
    require(!panel.visible() && owner.page == SettingsPage::Dock && !owner.invalid &&
            owner.requests == 1 && !panel.takeSettings() && !owner.result, "synchronous single consumption");
    button(110);
    require(owner.requests == 1 && panel.show(Launcher::Page::Search, 1.f, apps, false), "replay after close");
    button(103);
    button(110);
    require(!owner.invalid && owner.requests == 2 && owner.page == SettingsPage::Material &&
            !panel.takeSettings() && !owner.result, "material page dispatch");
    require(panel.show(Launcher::Page::Search, 1.f, apps, false), "app scope");
    SetWindowTextW(search, L"材质设置");
    press(VK_RETURN);
    require(owner.requests == 2 && owner.result && owner.result->source == apps.front().source,
            "settings shadowed an app with the same label");
    owner.result.reset();
    std::puts("L5: typed settings, synchronous consume once, IME refresh, expired click and app isolation passed");
}

#if defined(VITRA_L_STACKS)
// Exercise only a temporary root and owned HWNDs. No file is ever activated.
void streaming(Launcher& panel, const fs::path& root)
{
    const auto hwnd = panel.handle();
    const auto search = GetDlgItem(hwnd, 101);
    const auto child = root / L"child";
    struct Generated {
        fs::path directory;
        ~Generated()
        {
            std::error_code ec;
            for (int i = 1; i <= 1000; ++i)
                fs::remove(directory / (L"项目" + std::to_wstring(i) + L".txt"), ec);
        }
    } cleanup{child};
    for (int i = 1; i <= 1000; ++i)
        require(bool(std::ofstream(child / (L"项目" + std::to_wstring(i) + L".txt")) << i), "stack fixture");

    const auto wait = [&](const wchar_t* expected) {
        const auto deadline = GetTickCount64() + 6000;
        do {
            MSG msg{};
            while (PeekMessageW(&msg, hwnd, WM_TIMER, WM_TIMER, PM_REMOVE)) DispatchMessageW(&msg);
            wchar_t label[260]{};
            GetDlgItemTextW(hwnd, 110, label, ARRAYSIZE(label));
            if (IsWindowVisible(GetDlgItem(hwnd, 110)) && std::wstring_view(label) == expected) return;
            Sleep(2);
        } while (GetTickCount64() < deadline);
        throw std::runtime_error("async stack selection or timeout");
    };
    const auto press = [&](WPARAM key) { SendMessageW(search, WM_KEYDOWN, key, 0); };
    const auto open = [&] {
        require(panel.show(Launcher::Page::Folders, 1.f, {}, false), "open stacks");
        press(VK_RETURN);
        SetWindowTextW(search, L"child");
        wait(L"child");
        press(VK_RETURN);
        const auto deadline = GetTickCount64() + 6000;
        while (GetWindowTextLengthW(search) && GetTickCount64() < deadline) {
            MSG msg{};
            while (PeekMessageW(&msg, hwnd, WM_TIMER, WM_TIMER, PM_REMOVE)) DispatchMessageW(&msg);
            Sleep(2);
        }
        require(!GetWindowTextLengthW(search), "parent identity check and descent");
    };

    require(panel.show(Launcher::Page::Folders, 1.f, {}, false), "verify stale selection");
    press(VK_RETURN);
    SetWindowTextW(search, L"child");
    wait(L"child");
    press(VK_RETURN);
    // Return to the identical visible name before pumping the worker. A
    // matching label or request alone must never resurrect the old selection.
    SetWindowTextW(search, L"visible");
    SetWindowTextW(search, L"child");
    const auto settle = GetTickCount64() + 250;
    do {
        MSG msg{};
        while (PeekMessageW(&msg, hwnd, WM_TIMER, WM_TIMER, PM_REMOVE)) DispatchMessageW(&msg);
        Sleep(2);
    } while (GetTickCount64() < settle);
    require(GetWindowTextLengthW(search) == 5, "changed query replayed pending descent");
    press(VK_ESCAPE);
    open();
    press(VK_ESCAPE);
    require(!panel.visible(), "cancel while reading");
    open();
    SetWindowTextW(search, L"项目1000.txt");
    wait(L"项目1000.txt");
    require(GetFocus() == search, "typing focus changed during publication");
    SetWindowTextW(search, L"项目513.txt");
    wait(L"项目513.txt");
    SetWindowTextW(search, L"");
    UpdateWindow(hwnd);
    press(VK_NEXT);
    require(IsWindowEnabled(GetDlgItem(hwnd, 105)) != FALSE, "next stack page");
    press(VK_PRIOR);
    require(!IsWindowEnabled(GetDlgItem(hwnd, 105)), "return to first page");
    SendDlgItemMessageW(hwnd, 104, BM_CLICK, 0, 0);
    SendDlgItemMessageW(hwnd, 103, BM_CLICK, 0, 0);
    SetWindowTextW(search, L"child");
    wait(L"child");
    press(VK_ESCAPE);
    require(!panel.visible() && fs::exists(child / L"项目1000.txt"), "back or dismiss deleted an item");
    std::puts("L3: real S2 reader, close/reopen, 513/1000, filter, keyboard paging and return passed");

    const auto button = [&](int id) { SendDlgItemMessageW(hwnd, id, BM_CLICK, 0, 0); };
    const auto selectRoot = [&](const wchar_t* query) {
        require(panel.show(Launcher::Page::Search, 1.f, {{L"visible.txt", launcher::builtin(1)}}, true),
                "open filename scope");
        SetWindowTextW(search, query);
        button(104);
        press(VK_RETURN);
        panel.update({{L"visible.txt", launcher::builtin(2)}});
    };
    selectRoot(L"VISIBLE.TXT");
    wait(L"visible.txt");
    press(VK_F8);
    for (auto text : {L"child", L"项目513.txt", L"\\visible.txt", L"secret.txt"}) {
        SetWindowTextW(search, text);
        require(panel.visible() && !IsWindowVisible(GetDlgItem(hwnd, 110)),
                "folder, descendant, path or hidden item leaked into name-only results");
    }
    press(VK_ESCAPE);
    auto profile = launcher::Library::load(root);
    require(profile && profile->folders.size() == 1, "owned scope");
    const auto original = profile->folders.front();
    const auto missing = root / L"offline";
    require(fs::create_directory(missing) && profile->replaceFolder(original, missing.native()) &&
            profile->save(root) && fs::remove(missing), "disconnected fixture");
    const auto offline = profile->folders.front();
    selectRoot(L"");
    const auto deadline = GetTickCount64() + 6000;
    while (!IsWindowVisible(GetDlgItem(hwnd, 108)) && GetTickCount64() < deadline) {
        MSG msg{};
        while (PeekMessageW(&msg, hwnd, WM_TIMER, WM_TIMER, PM_REMOVE)) DispatchMessageW(&msg);
        Sleep(2);
    }
    require(IsWindowVisible(GetDlgItem(hwnd, 108)), "missing stack has no repair action");
    press(VK_ESCAPE);
    auto persisted = launcher::Library::load(root);
    require(persisted && persisted->folders.front() == offline && persisted->replaceFolder(offline, child.native()) &&
            persisted->save(root), "reference retained until explicit replacement");
    selectRoot(L"项目1000.txt");
    press(VK_ESCAPE);
    selectRoot(L"项目1000.txt");
    wait(L"项目1000.txt");
    SendMessageW(search, WM_IME_STARTCOMPOSITION, 0, 0);
    SetWindowTextW(search, L"项目513.txt");
    press(VK_RETURN);
    SendMessageW(search, WM_IME_ENDCOMPOSITION, 0, 0);
    wait(L"项目513.txt");
    require(panel.visible() && GetFocus() == search, "file IME or publication stole focus");
    button(104);
    require(!IsWindowVisible(GetDlgItem(hwnd, 108)), "old error survived scope switch");
    press(VK_ESCAPE);

    // Use the same worker as a real selection, with no Explorer callback.
    launcher::StackPanel probe;
    stack::Reader reader;
    const auto dir = persisted->folders.front();
    const auto request = reader.open(dir);
    std::vector<AppEntry> files;
    probe.view.begin(request, dir, dir, files);
    const auto until = GetTickCount64() + 6000;
    while (probe.view.request && GetTickCount64() < until) {
        if (auto batch = reader.take(request))
            probe.view.accept(std::move(*batch), stack::Reader::batchSize, files);
        else Sleep(2);
    }
    require(probe.view.snapshot && files.size() == 1000 && !probe.view.request &&
            !probe.verify(hwnd, files.size(), true) && probe.verify(hwnd, 0, true),
            "select first original entry after final batch");
    const auto verified = probe.check.get();
    constexpr bool hasS5 = launcher::CanValidateFile<stack::Batch, stack::Entry>;
    require(hasS5 ? verified == stack::Error::None : verified == stack::Error::Invalid,
            "file result must require S5 validation");
    if (hasS5) {
        const fs::path file = files.front().source;
        const auto moved = child / L"hold.tmp";
        fs::rename(file, moved);
        require(bool(std::ofstream(file) << "replacement"), "replace selected file at the same path");
        require(probe.verify(hwnd, 0, true), "recheck original file");
        const auto changed = probe.check.get();
        fs::remove(file);
        fs::rename(moved, file);
        require(changed == stack::Error::Changed, "worker accepted replacement as original");
    }
    probe.cancel(hwnd);
    reader.cancel();
    require(!probe.pending && persisted->replaceFolder(dir, original) && persisted->save(root),
            "file search wrote preferences or retained selection");
    std::puts(hasS5 ? "L5: S5 file validation passed" : "L5: no S5, file reveal refused");
    std::puts("L5: name-only scope, offline repair, 1000 files, close/reopen and IME passed");
}
#endif

void controls(const fs::path& root)
{
    Owner owner;
    WNDCLASSW cls{};
    cls.lpfnWndProc = Owner::proc;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = L"VitraLauncherTest";
    require(RegisterClassW(&cls) != 0, "test owner registration");
    const auto hwnd = CreateWindowExW(0, cls.lpszClassName, L"", WS_POPUP | WS_VISIBLE,
        20, 20, 32, 32, nullptr, nullptr, cls.hInstance, nullptr);
    require(hwnd != nullptr, "test owner");
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&owner));
    auto& panel = owner.panel;
    require(panel.create(hwnd, root), "launcher creation");
    const std::vector<AppEntry> apps{{L"Explorer", launcher::builtin(1)}, {L"Calculator", launcher::builtin(4)}};
    require(panel.show(Launcher::Page::Search, 1.f, {}, true), "show search");
    const auto search = GetDlgItem(panel.handle(), 101);
    require(search && panel.visible(), "native search field");
    SetWindowTextW(search, L"calc");
    panel.update(apps);
    SendMessageW(search, WM_KEYDOWN, VK_RETURN, 0);
    require(!panel.visible() && owner.result && owner.result->source == apps.back().source, "pending search preserved");
    owner.result.reset();
    require(panel.show(Launcher::Page::Search, 1.f, apps, false), "show icon selection");
    SetWindowTextW(search, L"calc");
    SendMessageW(search, WM_KEYDOWN, VK_F8, 0);
    require(!panel.visible() && owner.icon && owner.icon->source == apps.back().source && !owner.result,
            "customizing a search result never requests launch");
    owner.icon.reset();
    const std::vector<AppEntry> old{{L"微信工具", launcher::builtin(1)}, {L"微信工具", launcher::builtin(2)}};
    const std::vector<AppEntry> fresh{{L"微信", launcher::builtin(3)}, old[0], old[1]};
    for (bool tile : {false, true}) {
        require(panel.show(Launcher::Page::Search, 1.f, old, true), "show partial results");
        SetWindowTextW(search, L"微信");
        SendMessageW(search, WM_KEYDOWN, VK_DOWN, 0);
        if (tile) SetFocus(GetDlgItem(panel.handle(), 111));
        panel.update(fresh);
        const auto focus = tile ? GetDlgItem(panel.handle(), 112) : search;
        require(GetFocus() == focus, "refresh retained keyboard focus");
        SendMessageW(focus, WM_KEYDOWN, VK_RETURN, 0);
        require(owner.result && owner.result->source == old[1].source, "selection retained by source");
        owner.result.reset();
    }
    require(panel.show(Launcher::Page::Search, 1.f, old, true), "show IME search");
    SendMessageW(search, WM_IME_STARTCOMPOSITION, 0, 0);
    SetWindowTextW(search, L"微信");
    panel.update(fresh);
    SendMessageW(search, WM_KEYDOWN, VK_RETURN, 0);
    SendMessageW(panel.handle(), WM_COMMAND, MAKEWPARAM(110, BN_CLICKED),
                 reinterpret_cast<LPARAM>(GetDlgItem(panel.handle(), 110)));
    require(panel.visible() && !owner.result, "no activation while composing");
    SendMessageW(search, WM_IME_ENDCOMPOSITION, 0, 0);
    SendMessageW(search, WM_KEYDOWN, VK_RETURN, 1LL << 30);
    require(panel.visible() && !owner.result, "commit autorepeat ignored");
    SendMessageW(search, WM_KEYDOWN, VK_RETURN, 0);
    require(owner.result && owner.result->source == fresh[0].source, "committed exact result");
    owner.result.reset();
    require(panel.show(Launcher::Page::Search, 1.f, old, true), "show disappearing result");
    panel.update({fresh[0]});
    SendMessageW(search, WM_KEYDOWN, VK_RETURN, 0);
    require(panel.visible() && !owner.result, "no implicit substitute");
    SendMessageW(search, WM_KEYDOWN, VK_DOWN, 0);
    SendMessageW(search, WM_KEYDOWN, VK_RETURN, 0);
    require(owner.result && owner.result->source == fresh[0].source, "explicit reselection");
    owner.result.reset();
    require(panel.show(Launcher::Page::Grid, 1.f, apps, false), "show grid");
    UpdateWindow(panel.handle());
    SendMessageW(search, WM_KEYDOWN, VK_RIGHT, 0);
    SendMessageW(search, WM_KEYDOWN, VK_RETURN, 0);
    require(owner.result && owner.result->source == apps.back().source, "grid keyboard activation");
    owner.result.reset();
    organize(panel);
    require(!owner.result, "grid edit must never send a launch request");
    settingControls(owner);
    require(panel.show(Launcher::Page::Folders, 1.f, {}, false), "show folder stacks");
    SendDlgItemMessageW(panel.handle(), 110, BM_CLICK, 0, 0);
    require(panel.visible() && !owner.result, "stack click browses without launching");
    SendMessageW(search, WM_KEYDOWN, VK_ESCAPE, 0);
    require(!panel.visible(), "escape dismisses panel");
#if defined(VITRA_L_STACKS)
    streaming(panel, root);
    require(!owner.result && !owner.icon && owner.requests == 2, "browsing sent another action");
#endif
    require(panel.show(Launcher::Page::Recent, 1.f, apps, false), "show history");
    SendDlgItemMessageW(panel.handle(), 103, BM_CLICK, 0, 0);
    require(panel.remember(apps[0].source), "record after explicit opt-in");
    panel.close();
    auto saved = launcher::Library::load(root);
    require(saved && saved->tracking && saved->recent.size() == 1, "opt-in persists");
    require(panel.show(Launcher::Page::Recent, 1.f, apps, false), "reopen recent history");
    Launcher other;
    require(other.create(hwnd, root) && other.remember(apps[1].source), "second instance recording");
    // Simulate another app changing an unrelated parameter between the
    // consent UI being shown and the click. Only the privacy edit may rebase.
    saved = launcher::Library::load(root);
    require(saved && saved->recent.size() == 2, "shared history");
    saved->pictures.clear();
    require(saved->save(root), "peer pack change");
    SendDlgItemMessageW(panel.handle(), 103, BM_CLICK, 0, 0);
    saved = launcher::Library::load(root);
    require(saved && !saved->tracking && saved->recent.empty() && saved->pictures.empty(),
            "disable lost a race or overwrote a peer edit");
    require(other.remember(apps[0].source) && other.remember(apps[1].source), "stale writer should respect disable");
    saved = launcher::Library::load(root);
    require(saved && !saved->tracking && saved->recent.empty() && saved->pictures.empty(),
            "other instance resurrected tracking");
    SendDlgItemMessageW(panel.handle(), 103, BM_CLICK, 0, 0);
    require(panel.remember(apps[0].source), "re-enable after clear");
    Launcher third;
    require(third.create(hwnd, root), "clear-history peer");
    require(panel.show(Launcher::Page::Recent, 1.f, apps, false), "opening history for clear");
    SendDlgItemMessageW(panel.handle(), 104, BM_CLICK, 0, 0);
    require(!third.remember(apps[1].source), "stale append after clear was replayed");
    saved = launcher::Library::load(root);
    require(saved && saved->tracking && saved->recent.empty(), "clear changed opt-in or history was revived");
    std::puts("Launcher: stale writers rejected, disable and clear win, unrelated settings preserved");
    DestroyWindow(hwnd);
}
}

int main()
{
    const auto apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    Gdiplus::GdiplusStartupInput options;
    ULONG_PTR token{};
    if (FAILED(apartment) || Gdiplus::GdiplusStartup(&token, &options, nullptr) != Gdiplus::Ok) return 1;
    int exitCode = 0;
    try {
        Fixture fixture;
        listing_fixture::run();
        models(fixture.root);
        pictures(fixture.root);
        controls(fixture.root);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "launcher: %s\n", e.what());
        exitCode = 1;
    }
    Gdiplus::GdiplusShutdown(token);
    CoUninitialize();
    return exitCode;
}
