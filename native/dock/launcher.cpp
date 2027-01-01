// Adapted from Atrium Desktop 8fda9ca, native/core/ui/launchpad_model.h
// (grid navigation), ui/spotlight_results.cpp (prefix-first matching) and
// shell/folder_stacks.cpp (folder naming and deduplication). MIT, see
// third-party/atrium-dock/LICENSE. Copyright (c) 2026 wynter-yaxley and
// Atrium Desktop contributors.
#include "launcher.h"
#include "art.h"
#include "identity.h"
#include "visuals.h"
#include "secure_profile.h"
#include "launcher/search_bridge.h"

#include <commctrl.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <atomic>
#include <cmath>
#include <numeric>

namespace {
std::atomic<VgReplacePreferences> replaceStore{};
}

extern "C" void __cdecl vg_register_preferences(VgReplacePreferences callback)
{
    replaceStore.store(callback);
}

bool vitra::preferences::replace(uint32_t kind, std::span<const uint8_t> before, std::span<const uint8_t> after)
{
    const auto callback = replaceStore.load();
    return callback && before.size() <= UINT32_MAX && after.size() <= UINT32_MAX &&
           callback(kind, before.data(), uint32_t(before.size()), after.data(), uint32_t(after.size())) == 1;
}

namespace vitra::dock {
namespace launcher {
namespace {
constexpr auto filename = L"launcher.v1";

bool validKey(const std::wstring& key)
{
    return !key.empty() && key.size() < 1024 && key.find(L'\0') == std::wstring::npos;
}
}

int Grid::pages(int count) const
{
    return count <= 0 || capacity() <= 0 ? 0 : 1 + (count - 1) / capacity();
}

int Grid::move(int index, int count, int dx, int dy) const
{
    if (count <= 0 || columns <= 0 || rows <= 0) return -1;
    index = std::clamp(index, 0, count - 1);
    if (columns == 1) return std::clamp(index + dy + dx * rows, 0, count - 1);
    int page = index / capacity(), col = index % columns + dx;
    const int row = std::clamp((index % capacity()) / columns + dy, 0, rows - 1);
    if (col >= columns && page + 1 < pages(count)) { ++page; col = 0; }
    if (col < 0 && page > 0) { --page; col = columns - 1; }
    return std::min(count - 1, page * capacity() + row * columns + std::clamp(col, 0, columns - 1));
}

std::wstring builtin(uint64_t id) { return L"builtin:" + std::to_wstring(id); }

std::vector<size_t> matches(std::span<const AppEntry> apps, const std::wstring& text,
                            Ranker rank, uint64_t catalog, uint64_t queryId)
{
    std::vector<size_t> hits;
    const auto first = text.find_first_not_of(L" \t");
    if (first == std::wstring::npos) {
        hits.resize(apps.size());
        std::iota(hits.begin(), hits.end(), size_t{});
        return hits;
    }
    const auto query = text.substr(first, text.find_last_not_of(L" \t") - first + 1);
    std::vector<size_t> prefixes, others;
    wchar_t locale[LOCALE_NAME_MAX_LENGTH]{};
    const bool batch = rank && apps.size() <= 4096 && GetUserDefaultLocaleName(locale, ARRAYSIZE(locale));
    std::vector<Candidate> candidates;
    if (batch) candidates.reserve(apps.size());
    for (size_t i = 0; i < apps.size(); ++i) {
        const auto& name = apps[i].label;
        Local local = Local::Miss;
        if (CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE, name.data(), int(name.size()),
                            query.data(), int(query.size()), nullptr, nullptr, 0) == CSTR_EQUAL) {
            local = Local::Exact;
            hits.push_back(i);
        } else {
            const auto offset = FindNLSStringEx(LOCALE_NAME_USER_DEFAULT, FIND_FROMSTART | NORM_IGNORECASE,
                name.data(), int(name.size()), query.data(), int(query.size()), nullptr, nullptr, nullptr, 0);
            if (offset >= 0) {
                local = offset == 0 ? Local::Prefix : Local::Contains;
                (offset == 0 ? prefixes : others).push_back(i);
            }
        }
        if (batch) candidates.push_back({name, local});
    }
    hits.insert(hits.end(), prefixes.begin(), prefixes.end());
    hits.insert(hits.end(), others.begin(), others.end());
    if (!batch) return hits;
    auto reply = rank(catalog, queryId, query, locale, candidates);
    if (!reply || reply->catalog != catalog || reply->query != queryId ||
        reply->hits.size() > apps.size()) return hits;
    // Reject the whole reply on bad ordering, lost NLS hits or foreign indices.
    std::vector<bool> seen(apps.size());
    std::vector<size_t> ordered;
    int last = -1;
    for (const auto [i, reason] : reply->hits) {
        constexpr int scores[]{0, 1, 2, 3, 3, 4, 5, 5};
        if (size_t(reason) >= ARRAYSIZE(scores)) return hits;
        const int score = scores[size_t(reason)];
        if (i >= apps.size() || seen[i] || score < last ||
            (score == last && i < ordered.back()) ||
            (score == 0) != (candidates[i].local == Local::Exact) ||
            (score == 1) != (candidates[i].local == Local::Prefix) ||
            (score > 4 && candidates[i].local == Local::Contains)) return hits;
        seen[i] = true;
        ordered.push_back(i);
        last = score;
    }
    for (auto i : hits) if (!seen[i]) return hits;
    return ordered;
}

bool Library::remember(const std::wstring& key)
{
    if (!tracking || !validKey(key) || (!recent.empty() && identity::same(key, recent.front()))) return false;
    std::erase_if(recent, [&](const auto& item) { return identity::same(item, key); });
    recent.insert(recent.begin(), key);
    if (recent.size() > maxRecent) recent.resize(maxRecent);
    return true;
}

bool Library::addFolder(std::wstring path)
{
    if (folders.size() >= maxFolders || !localProgramFolder(path) ||
        std::any_of(folders.begin(), folders.end(), [&](const auto& item) { return identity::same(item, path); }))
        return false;
    folders.push_back(std::move(path));
    return true;
}

bool Library::replaceFolder(const std::wstring& expected, std::wstring path)
{
    const auto old = std::find(folders.begin(), folders.end(), expected);
    if (old == folders.end() || !localProgramFolder(path) ||
        std::any_of(folders.begin(), folders.end(), [&](const auto& item) { return identity::same(item, path); }))
        return false;
    *old = std::move(path);
    return true;
}

bool Library::save(const std::filesystem::path& directory)
{
    if (directory.empty() || folders.size() > maxFolders || recent.size() > maxRecent ||
        (!tracking && !recent.empty())) return false;
    // Versioned, bounded UTF-16 lists under user-scoped DPAPI. No plaintext
    // intermediate, including on the first opt-in and when clearing history.
    std::wstring plain = tracking ? L"VitraLauncher1+" : L"VitraLauncher1-";
    for (const auto* list : {&folders, &recent}) {
        plain.push_back(0);
        for (const auto& key : *list) {
            if (!validKey(key)) return false;
            plain += key;
            plain.push_back(0);
        }
    }
    plain.push_back(0);
    if (!pictures.empty() && !validKey(pictures)) return false;
    plain += pictures;
    return preferences::sealAndReplace(VG_LAUNCHER, plain, revision);
}

std::optional<Library> Library::load(const std::filesystem::path& directory)
{
    Library value;
    if (directory.empty()) return value;
    preferences::Buffer clear;
    if (!preferences::openSealed(directory / filename, clear, value.revision)) return {};
    if (value.revision.empty()) return value;
    std::wstring_view text(reinterpret_cast<const wchar_t*>(clear.data.pbData), clear.data.cbData / sizeof(wchar_t));
    constexpr std::wstring_view magic = L"VitraLauncher1";
    if (!text.starts_with(magic)) return {};
    text.remove_prefix(magic.size());
    if (text.empty() || (text.front() != L'+' && text.front() != L'-')) return {};
    value.tracking = text.front() == L'+';
    text.remove_prefix(1);
    for (auto* list : {&value.folders, &value.recent}) {
        if (text.empty() || text.front() != 0) return {};
        text.remove_prefix(1);
        const auto limit = list == &value.folders ? maxFolders : (value.tracking ? maxRecent : 0);
        while (!text.empty() && text.front()) {
            const auto end = text.find(L'\0');
            if (end >= 1024 || list->size() >= limit) return {};
            list->emplace_back(text.substr(0, end));
            text.remove_prefix(end + 1);
        }
    }
    if (text.empty() || text.front() != 0) return {};
    text.remove_prefix(1);
    value.pictures.assign(text);
    if (!value.pictures.empty() && !validKey(value.pictures)) return {};
    return value;
}
} // namespace launcher

namespace {
constexpr int queryId = 101, closeId = 102, primaryId = 103, secondaryId = 104;
constexpr int prevId = 105, nextId = 106, categoryId = 107, replaceId = 108, firstTile = 110, maxTiles = 24;
constexpr int top = 113, bottom = 62;

struct SettingRow {
    const wchar_t* title;
    launcher::SettingsPage page;
};
constexpr SettingRow settingRows[] = {
    {L"琉境 · 材质设置", launcher::SettingsPage::Material},
    {L"琉境 · Dock 设置", launcher::SettingsPage::Dock}
};

void cancelPress(HWND window, int first = firstTile)
{
    const auto pressed = GetCapture();
    if (pressed && IsChild(window, pressed) && GetDlgCtrlID(pressed) >= first)
        SendMessageW(pressed, WM_CANCELMODE, 0, 0);
}

std::wstring pickFolder(HWND owner, const wchar_t* title)
{
    using Microsoft::WRL::ComPtr;
    ComPtr<IFileOpenDialog> picker;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(picker.GetAddressOf())))) return {};
    picker->SetTitle(title);
    if (FAILED(picker->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST |
                                  FOS_NODEREFERENCELINKS | FOS_NOCHANGEDIR | FOS_DONTADDTORECENT)) ||
        FAILED(picker->Show(owner))) return {};
    ComPtr<IShellItem> item;
    PWSTR path{};
    if (FAILED(picker->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) return {};
    std::wstring value(path);
    CoTaskMemFree(path);
    return value;
}

// A stack is a browser, not an executable allow-list. Reveal files in Explorer
// without invoking their shell verbs, script hosts, or embedded link targets.
bool revealFile(std::wstring directory, const std::wstring& path)
{
    if (!localProgramFolder(directory) || std::filesystem::path(path).parent_path() != directory) return false;
    const auto flags = GetFileAttributesW(path.c_str());
    if (flags == INVALID_FILE_ATTRIBUTES || (flags & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY |
        FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_SYSTEM))) return false;
    auto item = ILCreateFromPathW(path.c_str());
    if (!item) return false;
    const auto hr = SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
    ILFree(item);
    return SUCCEEDED(hr);
}

uint64_t builtinId(const std::wstring& source)
{
    if (source.size() == 9 && source.starts_with(L"builtin:") && source.back() >= L'1' && source.back() <= L'8')
        return uint64_t(source.back() - L'0');
    return 0;
}
}

Launcher::~Launcher()
{
    stop();
    if (window) DestroyWindow(window);
    if (font) DeleteObject(font);
}

void Launcher::stop()
{
#if defined(VITRA_L_STACKS)
    stackPanel.cancel(window);
    stackPanel.reader.reset();
#endif
    icons.stop();
}

bool Launcher::create(HWND parent, std::filesystem::path profile)
{
    owner = parent;
    directory = std::move(profile);
    reload();
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = proc;
    wc.lpszClassName = L"VitraDockLauncher";
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_CONTROLPARENT,
        wc.lpszClassName, L"琉境 · 启动台",
        WS_POPUP | WS_CLIPCHILDREN, 0, 0, 1, 1, owner, nullptr, wc.hInstance, this);
    return window && SetLayeredWindowAttributes(window, 0, 255, LWA_ALPHA);
}

int Launcher::px(int value) const { return int(std::lround(value * scale)); }

bool Launcher::show(Page next, float dpi, std::vector<AppEntry> entries, bool pending)
{
    if (!window || modal) return false;
    if (next == Page::Recent || next == Page::Folders) reload();
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &info)) return false;
    const auto work = info.rcWork;
    scale = std::min({dpi, (work.right - work.left) / 440.f, (work.bottom - work.top) / 322.f});
    if (scale < .7f) return false;
    page = next;
    scope = Scope::Apps;
    setting.reset();
    openGroup.reset();
    moving.reset();
    member.reset();
    lifted.reset();
    organized = filtered = renaming = false;
    width = std::min(px(page == Page::Search ? 614 : 762), int(work.right - work.left) - px(20));
    height = std::min(px(556), int(work.bottom - work.top) - px(20));
    grid = page == Page::Search ? launcher::Grid{1, std::clamp((height - px(top + bottom)) / px(55), 1, 7)} :
        launcher::Grid{std::clamp((width - px(32)) / px(116), 3, 6),
                       std::clamp((height - px(top + bottom)) / px(94), 1, 4)};
    iconSize = px(page == Page::Search ? 34 : 48);
#if defined(VITRA_L_STACKS)
    defaultGrid = grid;
#endif
    refreshing = true;
    for (int id = queryId; id < firstTile + maxTiles; ++id) {
        if (id > replaceId && id < firstTile) continue;
        if (GetDlgItem(window, id)) continue;
        const bool edit = id == queryId;
        const auto child = CreateWindowExW(0, edit ? L"EDIT" : L"BUTTON", L"", WS_CHILD | WS_TABSTOP |
            (edit ? ES_AUTOHSCROLL : BS_OWNERDRAW), 0, 0, 1, 1, window, reinterpret_cast<HMENU>(INT_PTR(id)),
            GetModuleHandleW(nullptr), nullptr);
        if (!child || !SetWindowSubclass(child, childProc, 1, reinterpret_cast<DWORD_PTR>(this))) {
            if (child) DestroyWindow(child);
            refreshing = false;
            return false;
        }
    }
    search = GetDlgItem(window, queryId);
    auto old = font;
    font = CreateFontW(-px(15), 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    SendMessageW(search, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
    if (old) DeleteObject(old);
    SendMessageW(search, EM_SETLIMITTEXT, 128, 0);
    SendMessageW(search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(
        page == Page::Folders ? L"筛选当前文件夹" : page == Page::Recent ? L"筛选应用" :
        L"搜索应用，也可以输入 =2+3 或 1 小时转分钟"));
    SetWindowTextW(search, L"");
    SetWindowTextW(window, page == Page::Grid ? L"琉境 · 启动台" : page == Page::Search ? L"琉境 · 搜索应用" :
                          page == Page::Folders ? L"琉境 · 文件夹堆栈" : L"琉境 · 最近使用");
    SetWindowPos(search, nullptr, px(32), px(68), width - px(64), px(25), SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    const auto place = [&](int id, const wchar_t* name, int x, int y, int w) {
        const auto child = GetDlgItem(window, id);
        SetWindowTextW(child, name);
        SetWindowPos(child, nullptr, x, y, px(w), px(34), SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    };
    place(closeId, L"关闭", width - px(82), px(13), 62);
    place(categoryId, L"分类预览", width - px(184), px(13), 94);
    place(replaceId, L"重选目录", width - px(184), px(13), 94);
    place(prevId, L"上页", width - px(146), height - px(48), 60);
    place(nextId, L"下页", width - px(80), height - px(48), 60);
    place(primaryId, L"", px(20), height - px(48), 105);
    place(secondaryId, L"", px(130), height - px(48), 105);
    auto region = CreateRoundRectRgn(0, 0, width + 1, height + 1, px(36), px(36));
    if (region && !SetWindowRgn(window, region, FALSE)) DeleteObject(region);
    if (page != Page::Folders) icons.start(window);
    wheel = 0;
    composing = reselect = false;
    committed.clear();
    trail.clear();
    catalog = std::move(entries);
    choice.reset();
    loading = pending;
    refreshing = false;
    rebuild();
    if (!SetWindowPos(window, HWND_TOPMOST, (work.left + work.right - width) / 2,
                      (work.top + work.bottom - height) / 2, width, height, SWP_SHOWWINDOW)) {
        close();
        return false;
    }
    SetForegroundWindow(window);
    SetFocus(search);
    return true;
}

void Launcher::close(bool refocus)
{
    if (!window || !search || refreshing) return;
    cancelPress(window, primaryId);
    organization.reset();
    organized = false;
    layoutCatalog = 0;
#if defined(VITRA_L_STACKS)
    stackPanel.cancel(window);
#endif
    refreshing = true;
    if (visible()) ShowWindow(window, SW_HIDE);
    icons.update({}, 1, GetTickCount64());
    composing = false;
    committed.clear();
    SetWindowTextW(search, L"");
    for (int i = 0; i < maxTiles; ++i) SetDlgItemTextW(window, firstTile + i, L"");
    refreshing = false;
    results.clear();
    if (!answerText.empty()) SetWindowTextW(window, L"琉境 · 启动台");
    answerText.clear();
    serial += items.size() + 1;
    items.clear();
    trail.clear();
    catalog.clear();
    sources.clear();
    message.clear();
    if (refocus && IsWindowVisible(owner)) { SetForegroundWindow(owner); SetFocus(owner); }
}

bool Launcher::reload()
{
    auto fresh = launcher::Library::load(directory);
    if (!fresh) {
        // Never present a stale history if the latest opt-in cannot be read.
        library.tracking = false;
        library.recent.clear();
        return false;
    }
    if (fresh->pictures != library.pictures && !pictures.load(fresh->pictures)) pictures.load({});
    library = std::move(*fresh);
    return true;
}

bool Launcher::commit(launcher::Library next, bool privacy)
{
    const bool disable = !next.tracking;
    // Never replay a stale folder edit, opt-in or recent item. Only the
    // explicit clear/disable command can be rebased onto another writer's
    // profile, preserving unrelated fields and any newer opt-out.
    for (int attempt = 0; ; ++attempt) {
        if (next.save(directory)) {
            library = std::move(next);
            return true;
        }
        if (privacy && attempt < 3) Sleep(4);
        if (!reload() || !privacy || attempt == 3) break;
        next = library;
        if (disable) next.tracking = false;
        next.recent.clear();
    }
    if (visible()) rebuild();
    message = L"配置已变化或暂时无法保存，请重试";
    InvalidateRect(window, nullptr, FALSE);
    return false;
}

bool Launcher::remember(const std::wstring& source)
{
    if (!library.tracking) return true;
    auto next = library;
    return !next.remember(source) || commit(std::move(next)) || !library.tracking;
}

bool Launcher::choosePack()
{
    const auto answer = MessageBoxW(owner,
        L"选择本地图标包文件夹？\n\n请用应用名称、程序文件名或应用 ID 命名 PNG 图片，"
        L"例如 notepad.png。单张上限 1024 × 1024、2 MiB。\n\n选择“否”可恢复默认图标。",
        L"琉境 · 自定义图标包", MB_YESNOCANCEL | MB_ICONQUESTION | MB_TOPMOST);
    if (!IsWindowVisible(owner) || (answer != IDYES && answer != IDNO)) return false;
    auto path = answer == IDYES ? pickFolder(owner, L"选择包含 PNG 图片的本地文件夹") : std::wstring{};
    if (!IsWindowVisible(owner) || (answer == IDYES && path.empty())) return false;
    auto nextPack = pictures;
    if (!nextPack.load(path)) {
        MessageBoxW(owner, L"未找到可用的本地 PNG 图标。原图标保持不变。", L"琉境 · 自定义图标包",
                    MB_ICONINFORMATION | MB_TOPMOST);
        return false;
    }
    auto next = library;
    next.pictures = nextPack.directory();
    if (!commit(std::move(next))) {
        MessageBoxW(owner, L"无法保存图标包设置。原图标保持不变。", L"琉境 · 自定义图标包",
                    MB_ICONINFORMATION | MB_TOPMOST);
        return false;
    }
    pictures = std::move(nextPack);
    return true;
}

void Launcher::update(std::vector<AppEntry> entries)
{
    if (!visible() || page == Page::Folders) return;
    // A replacement grid without a newly attested layout is search-only.
    if (!loading) {
        if (page != Page::Grid) return;
        setLayout(std::nullopt);
    }
    if (scope != Scope::Apps) {
        // No application row participates in either of these selections.
        catalog = std::move(entries);
        loading = false;
        return;
    }
    // A newly indexed prefix match can reorder the results under a pressed
    // tile. Cancel its pending click and keep keyboard focus on the same app.
    cancelPress(window);
    const bool invalidated = reselect;
    const auto focused = GetFocus();
    const bool tile = focused && IsChild(window, focused) && GetDlgCtrlID(focused) >= firstTile;
    const bool keep = !results.empty();
    const auto previous = keep ? items[results[current]].source : std::wstring{};
    catalog = std::move(entries);
    loading = false;
    rebuild();
    if (invalidated) {
        reselect = true;
        SetFocus(search);
    } else if (keep) {
        const auto match = std::find_if(results.begin(), results.end(),
            [&](size_t i) { return items[i].source == previous; });
        if (match == results.end()) {
            reselect = true;
            SetFocus(search);
        } else {
            display(int(match - results.begin()));
            if (tile) SetFocus(GetDlgItem(window, firstTile + current % grid.capacity()));
        }
    }
}

void Launcher::changeScope(Scope next)
{
    if (page != Page::Search || composing) return;
    cancelPress(window, primaryId);
    scope = next;
    trail.clear();
    answerText.clear();
    const auto title = scope == Scope::Settings ? L"琉境 · 设置" :
                       scope == Scope::Files ? L"琉境 · 文件名搜索" : L"琉境 · 搜索应用";
    const auto hint = scope == Scope::Settings ? L"查找材质或 Dock 设置" :
                      scope == Scope::Files ? L"选择堆栈，在当前目录按文件名查找" :
                      L"搜索应用，也可以输入 =2+3 或 1 小时转分钟";
    SetWindowTextW(window, title);
    SendMessageW(search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(hint));
    if (scope == Scope::Files && !reload()) library.folders.clear();
    rebuild();
    SetFocus(search);
}

void Launcher::rebuild()
{
#if defined(VITRA_L_STACKS)
    stackPanel.cancel(window);
#endif
    message.clear();
    serial += items.size() + 1;
    items.clear();
    folders = 0;
    if (browsing()) {
        if (trail.empty()) {
            for (const auto& path : library.folders)
                items.push_back({scope == Scope::Files ? path : std::filesystem::path(path).filename().native(), path});
            folders = items.size();
#if defined(VITRA_L_STACKS)
        } else if (!stackPanel.begin(window, trail.front(), trail.back(), items)) {
            message = L"暂时无法读取，请刷新或返回上层";
        }
#else
        } else if (auto group = folderEntries(trail.back())) {
            folders = group->folders.size();
            items = std::move(group->folders);
            items.insert(items.end(), group->files.begin(), group->files.end());
            if (group->truncated) message = L"仅显示部分项目";
        } else message = L"无法读取此本地文件夹";
#endif
    } else if (page == Page::Recent) {
        for (const auto& key : library.recent) {
            const auto entry = std::find_if(catalog.begin(), catalog.end(), [&](const AppEntry& app) {
                return identity::same(key, app.source);
            });
            if (entry != catalog.end()) items.push_back(*entry);
        }
    } else if (scope == Scope::Apps) {
        organized = page == Page::Grid && !loading && organization && organization->refresh(catalog);
        filtered = false;
        items = organized ? organization->entries({}) : catalog;
    }
    filter();
}

void Launcher::filterItems()
{
    if (!composing) {
        wchar_t query[129]{};
        GetWindowTextW(search, query, ARRAYSIZE(query));
        committed = query;
        reselect = false;
    }
    if (scope == Scope::Settings) {
        results.clear();
        for (size_t i = 0; i < ARRAYSIZE(settingRows); ++i) {
            if (committed.empty() || FindNLSStringEx(LOCALE_NAME_USER_DEFAULT, FIND_FROMSTART | NORM_IGNORECASE,
                    settingRows[i].title, -1, committed.data(), int(committed.size()), nullptr, nullptr, nullptr, 0) >= 0)
                results.push_back(i);
        }
        display(0);
        return;
    }
    const bool apps = scope == Scope::Apps && (page == Page::Grid || page == Page::Search);
    // A calculation never becomes an AppEntry. There is no default launch
    // target behind the answer, even while a catalog refresh is pending.
    if (apps && !committed.empty()) {
        const auto value = launcher::answer(committed);
        if (value || committed.front() == L'=') {
            const auto heading = !value ? L"请检查算式" :
                value->kind == launcher::AnswerKind::Calculation ? L"计算结果" : L"换算结果";
            answerText = value ? value->text : L"请输入完整且有效的算式";
            const auto caption = std::wstring(L"琉境 · ") + heading + L"　" + answerText;
            SetWindowTextW(window, caption.c_str());
            results.clear();
            display(0);
            return;
        }
    }
    if (!answerText.empty()) {
        answerText.clear();
        SetWindowTextW(window, page == Page::Search ? L"琉境 · 搜索应用" : L"琉境 · 启动台");
    }
    // Root selection is explicit. Preserve the typed filename through the
    // chooser and compare it only with direct child names, never their paths.
    const bool picking = scope == Scope::Files && trail.empty();
    results = launcher::matches(items, picking ? L"" : committed, apps ? ranker : nullptr, serial, querySerial);
#if defined(VITRA_L_STACKS)
    if (scope == Scope::Files && !picking)
        std::erase_if(results, [&](size_t i) { return stackPanel.view.folder(i); });
#endif
    display(0);
}

void Launcher::display(int index)
{
    // Buttons are reused across pages. A mouse-up must not select the new
    // occupant of a pressed slot. A real drag keeps its original source.
    if (!lifted || !dragging) cancelPress(window);
    const int count = int(results.size());
    current = std::clamp(index, 0, std::max(0, count - 1));
#if defined(VITRA_L_STACKS)
    grid = defaultGrid;
    if (page == Page::Folders) {
        const RECT viewport{px(16), px(top), width - px(16), height - px(bottom)};
        if (const auto rows = stackPanel.arrange(window, owner, font, viewport, scale, current, items, results))
            grid = {1, rows};
    }
#endif
    const int first = current / grid.capacity() * grid.capacity();
    const int cellWidth = (width - px(32)) / grid.columns, cellHeight = (height - px(top + bottom)) / grid.rows;
    const auto focus = GetFocus();
    sources.clear();
    for (int i = 0; i < maxTiles; ++i) {
        const auto child = GetDlgItem(window, firstTile + i);
        if (i >= grid.capacity() || first + i >= count) {
            ShowWindow(child, SW_HIDE);
            continue;
        }
        const auto record = results[first + i];
        if (scope == Scope::Apps && !browsing() && !groupTile(record)) {
            const auto& item = items[record];
            const auto system = builtinId(item.source);
            IconSource source{system ? system : uint64_t(16 + i), serial + results[first + i], nullptr, 0,
                              system ? std::wstring{} : item.source};
            pictures.decorate(source, item.label);
            if (!system || source.style == IconSource::Style::Pack) sources.push_back(std::move(source));
        }
        SetWindowTextW(child, scope == Scope::Settings ? settingRows[record].title : items[record].label.c_str());
#if defined(VITRA_L_STACKS)
        if (stackPanel.placement) {
            stackPanel.place(window, child, i);
            InvalidateRect(child, nullptr, FALSE);
            continue;
        }
        if (stackPanel.shaped[i]) {
            SetWindowRgn(child, nullptr, FALSE);
            stackPanel.shaped[i] = false;
        }
#endif
        SetWindowPos(child, nullptr, px(16) + i % grid.columns * cellWidth, px(top) + i / grid.columns * cellHeight,
                     cellWidth, cellHeight, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        InvalidateRect(child, nullptr, FALSE);
    }
    icons.update(sources, iconSize, GetTickCount64());
    const auto button = [&](int id, const wchar_t* text) {
        const auto child = GetDlgItem(window, id);
        if (text) SetWindowTextW(child, text);
        ShowWindow(child, text ? SW_SHOW : SW_HIDE);
        InvalidateRect(child, nullptr, FALSE);
    };
    button(categoryId, arranging() && layoutCatalog && categories && !openGroup && !moving &&
           !renaming && !organization->previewing() && count ? L"分类预览" : nullptr);
#if defined(VITRA_L_STACKS)
    button(replaceId, browsing() && trail.size() == 1 && stackPanel.unavailable ? L"重选目录" : nullptr);
#else
    button(replaceId, nullptr);
#endif
    if (arranging() && organization->previewing()) {
        button(primaryId, openGroup ? L"返回预览" : L"应用分类");
        button(secondaryId, L"取消预览");
    } else if (arranging()) {
        button(primaryId, renaming ? L"确认名称" : moving ? L"放在此处" : openGroup ? L"移出" : L"移动");
        button(secondaryId, renaming ? L"取消" : moving ? (member || groupTile(*moving) ? L"取消" : L"合组") :
               openGroup ? L"返回上层" : organization->canUndo() ? L"撤销" : nullptr);
    } else if (page == Page::Recent) {
        button(primaryId, library.tracking ? L"停止并清空" : L"开启记录");
        button(secondaryId, library.recent.empty() ? nullptr : L"清空记录");
    } else if (page == Page::Folders) {
        button(primaryId, trail.empty() ? L"＋ 添加堆栈" : L"返回上层");
        button(secondaryId, trail.empty() ? (count ? L"移除所选" : nullptr) : L"刷新");
    } else if (page == Page::Search && answerText.empty()) {
        button(primaryId, scope == Scope::Apps ? L"琉境设置" : L"搜索应用");
#if defined(VITRA_L_STACKS)
        button(secondaryId, scope != Scope::Files ? L"文件名搜索" : trail.empty() ? L"刷新目录" : L"更换范围");
#else
        button(secondaryId, nullptr);
#endif
    } else {
        button(primaryId, nullptr);
        button(secondaryId, nullptr);
    }
    EnableWindow(GetDlgItem(window, prevId), first > 0);
    EnableWindow(GetDlgItem(window, nextId), first + grid.capacity() < count);
    if (focus && IsChild(window, focus) && (!IsWindowVisible(focus) || !IsWindowEnabled(focus))) SetFocus(search);
    InvalidateRect(window, nullptr, FALSE);
}

void Launcher::paint(HDC dc) const
{
    const auto& c = theme::colors();
    const int saved = SaveDC(dc);
    const RECT client{0, 0, width, height};
    SetDCBrushColor(dc, c.panel);
    FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    {
        using namespace visuals;
        Graphics g(dc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        const RectF bounds(.5f, .5f, float(width - 1), float(height - 1));
        const RectF field(float(px(20)), float(px(56)), float(width - px(40)), float(px(44)));
        edge(g, bounds, px(18) * 1.f, brush(c.outline), 1);
        box(g, field, px(12) * 1.f, brush(c.card), brush(c.card));
        edge(g, field, px(12) * 1.f, brush(c.accent, c.contrast ? 255 : 160), scale);
    }
    if (font) SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    const auto text = [&](const std::wstring& value, RECT rect, COLORREF ink, UINT flags = DT_LEFT) {
        SetTextColor(dc, ink);
        DrawTextW(dc, value.c_str(), -1, &rect, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS | flags);
    };
    const auto heading = scope == Scope::Settings ? L"琉境设置" : scope == Scope::Files ? L"文件搜索" :
                         page == Page::Grid ? L"启动台" : page == Page::Search ? L"搜索应用" :
                         page == Page::Folders ? L"文件夹堆栈" : L"最近使用";
    text(heading, {px(24), px(12), px(115), px(47)}, c.accent);
    std::wstring info = answerText.empty() ? message : L"仅显示结果 · 不会启动应用";
    if (loading && page == Page::Grid && answerText.empty()) info = L"正在读取本机应用…";
    else if (reselect && !browsing()) info = L"列表已更新，请用方向键重新选择";
    if (info.empty()) {
        if (arranging()) {
            if (organization->previewing()) info = openGroup ? L"分类预览 · " + organization->tiles()[*openGroup].name :
                L"分类预览 · 可查看组内应用，确认后一次保存";
            else if (renaming) info = L"输入组名，Enter 确认，Esc 取消";
            else if (moving) info = L"方向键或翻页选位置，Enter 放置，Esc 取消";
            else if (openGroup) info = organization->tiles()[*openGroup].name + L" · Esc 返回上层";
            else if (!results.empty() && groupTile(results[current])) info = L"Enter 打开组 · F2 改名 · Ctrl+U 解组";
            else info = L"拖动排序 · Ctrl 拖动合组 · Ctrl+Z 撤销 · F8 改固定项图标";
        } else if (scope == Scope::Settings) {
            info = L"Enter 打开所选设置页";
        } else if (scope == Scope::Files) {
            info = trail.empty() ? L"先选一个堆栈 · 仅查当前目录" : L"仅定位 · " + trail.front();
#if defined(VITRA_L_STACKS)
            if (stackPanel.pending) info = L"正在核对所选文件…";
#endif
        } else if (page == Page::Folders) {
            if (trail.empty()) info = results.empty() ? L"仅保存在本机" : items[results[current]].source;
#if defined(VITRA_L_STACKS)
            else if (stackPanel.pending) info = L"正在核对所选项目…";
            else if (stackPanel.view.request) info = L"读取中 · " + std::to_wstring(items.size()) + L" 项";
            else if (!results.empty()) info = L"文件只定位 · " + items[results[current]].label;
#endif
            else info = L"文件在资源管理器定位  ·  " + trail.back();
        } else if (loading) info = L"正在读取本机应用…";
        else if (page == Page::Recent) info = L"仅记录从琉境启动的应用，最多 16 条";
        else info = std::to_wstring(results.size()) + L" 个应用 · 方向键选择 · Enter 启动 · F8 改固定项图标";
    }
    const int right = IsWindowVisible(GetDlgItem(window, categoryId)) ||
                      IsWindowVisible(GetDlgItem(window, replaceId)) ? 190 : 87;
    text(info, {px(119), px(12), width - px(right), px(47)}, message.empty() ? c.secondary : c.destructive);
    if (results.empty()) {
        std::wstring empty = answerText.empty() ? L"没有匹配项" : answerText;
        if (scope == Scope::Files && trail.empty()) empty = L"请先到文件夹堆栈添加本地目录";
        if (!GetWindowTextLengthW(search)) {
            if (page == Page::Folders) empty = trail.empty() ? L"添加本地文件夹，快速浏览其中的内容" : L"没有可显示的项目";
            else if (page == Page::Recent) empty = library.tracking ? L"还没有可用的记录" : L"最近使用已关闭。开启后仅在本机加密保存。";
        }
        text(empty, {px(18), px(top), width - px(18), height - px(bottom)}, c.secondary, DT_CENTER);
    }
    const auto n = grid.pages(int(results.size()));
    const auto index = n ? current / grid.capacity() + 1 : 0;
    text(std::to_wstring(index) + L" / " + std::to_wstring(n),
         {px(16), height - px(48), width - px(159), height - px(14)}, c.secondary, DT_RIGHT);
    if (!arranging() && (page == Page::Grid || (page == Page::Search && !answerText.empty())))
        text(L"PgUp / PgDn 翻页  ·  Esc 关闭", {px(24), height - px(48), width - px(255), height - px(14)}, c.secondary);
    RestoreDC(dc, saved);
}

void Launcher::draw(const DRAWITEMSTRUCT& item) const
{
    const auto& c = theme::colors();
    const auto dc = item.hDC;
    const auto saved = SaveDC(dc);
    auto r = item.rcItem;
    SetDCBrushColor(dc, c.panel);
    FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    const int offset = int(item.CtlID) - firstTile;
    const int index = current / grid.capacity() * grid.capacity() + offset;
    const bool tile = offset >= 0 && index < int(results.size());
    const bool active = (item.itemState & (ODS_FOCUS | ODS_SELECTED)) || (tile && index == current);
    const bool down = (item.itemState & ODS_SELECTED) != 0;
    const auto fill = down ? c.press : active ? c.selection : c.card;
#if defined(VITRA_L_STACKS)
    if (tile && stackPanel.placement) {
        const auto& cell = stackPanel.cells[offset];
        const auto& label = cell.label;
        Tile image;
        image.app = stackPanel.view.folder(results[index]) ? 1 : 3;
        const auto& entry = items[results[index]];
        using namespace visuals;
        {
            Graphics g(dc);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            const float cx = (label.left + label.right) * .5f;
            const float cy = (label.top + label.bottom) * .5f;
            g.TranslateTransform(cx, cy);
            g.RotateTransform(cell.angle * 57.29578f);
            g.TranslateTransform(-cx, -cy);
            RectF bounds(float(label.left) + 1, float(label.top) + 1,
                         float(label.right - label.left) - 2, float(label.bottom - label.top) - 2);
            box(g, bounds, float(px(12)), brush(fill), brush(fill));
            if (active || c.contrast) edge(g, bounds, float(px(12)), brush(c.accent), scale);
            const auto pad = float(px(8));
            bounds.Inflate(-pad, 0.f);
            if (!stackPanel.placement->placement.fan) {
                const float gap = cell.icon.right + pad - bounds.X;
                bounds.X += gap;
                bounds.Width -= gap;
            }
            StringFormat format;
            format.SetFormatFlags(StringFormatFlagsNoWrap);
            format.SetTrimming(StringTrimmingEllipsisCharacter);
            format.SetLineAlignment(StringAlignmentCenter);
            Font face(dc, font);
            SolidBrush ink(brush(active && c.contrast ? GetSysColor(COLOR_HIGHLIGHTTEXT) : c.text));
            g.DrawString(entry.label.c_str(), -1, &face, bounds, &format, &ink);
        }
        paintGlyph(dc, cell.icon, image);
        RestoreDC(dc, saved);
        return;
    }
#endif
    if (active || !tile) {
        using namespace visuals;
        Graphics g(dc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        RectF card(2.f, 2.f, float(r.right - 4), float(r.bottom - 4));
        box(g, card, px(10) * 1.f, brush(fill), brush(fill));
        if (active || c.contrast) edge(g, card, px(10) * 1.f, brush(c.accent), scale);
    }
    wchar_t label[260]{};
    GetWindowTextW(item.hwndItem, label, ARRAYSIZE(label));
    UINT flags = DT_CENTER;
    if (tile && scope != Scope::Settings) {
        const auto record = results[index];
        const auto& entry = items[record];
        const bool list = page == Page::Search;
        const int x = list ? px(14) : (r.right - iconSize) / 2;
        const int y = (r.bottom - iconSize - (list ? 0 : px(24))) / 2;
        Tile image;
        image.app = browsing() ? (record < folders ? 1 : 3) : builtinId(entry.source);
#if defined(VITRA_L_STACKS)
        if (stackPanel.view.snapshot) image.app = stackPanel.view.folder(record) ? 1 : 3;
#endif
        if (!browsing()) image.icon = icons.find(image.app ? image.app : uint64_t(16 + offset));
        if (groupTile(record)) {
            image.app = 1;
            image.icon = {};
        }
        paintGlyph(dc, {x, y, x + iconSize, y + iconSize}, image);
        if (list) { r.left = x + iconSize + px(15); flags = DT_LEFT; }
        else { r.top = y + iconSize + px(3); r.bottom = r.top + px(23); }
    }
    InflateRect(&r, -px(6), 0);
    SetBkMode(dc, TRANSPARENT);
    if (font) SelectObject(dc, font);
    SetTextColor(dc, (item.itemState & ODS_DISABLED) ? c.muted : active && c.contrast ?
                    GetSysColor(COLOR_HIGHLIGHTTEXT) : c.text);
    DrawTextW(dc, label, -1, &r, flags | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    RestoreDC(dc, saved);
}

void Launcher::choose(int index, bool customize)
{
    if (composing || index < 0 || index >= int(results.size())) return;
    const auto record = results[index];
    if (scope == Scope::Settings) {
        if (customize || reselect || record >= ARRAYSIZE(settingRows) || !visible() || refreshing || modal) return;
        const auto requested = settingRows[record].page;
        close(true);
        setting = requested;
        SendMessageW(owner, settingsRequested, 0, 0);
        setting.reset();
        return;
    }
    if (customize && (browsing() || reselect || moving || refreshing ||
                      (arranging() && organization->previewing()) ||
                      renaming || lifted || groupTile(record))) return;
    const auto item = items[record];
    if (arranging()) {
        if (renaming) return;
        if (moving) {
            current = index;
            editGrid(primaryId);
            return;
        }
        if (groupTile(record)) {
            openGroup = record;
            showTiles(0);
            return;
        }
        if (organization->previewing()) return;
    }
    if (!browsing()) {
        close(true);
        choice = item;
        SendMessageW(owner, customize ? customizeIcon : selected, 0, 0);
        choice.reset();
#if defined(VITRA_L_STACKS)
    } else if (!trail.empty()) {
        if (current != index) {
            stackPanel.pending.reset();
            display(index);
        }
        if (stackPanel.pending) return;
        if (!stackPanel.verify(window, record, querySerial, scope == Scope::Files))
            message = L"暂时无法核对，请稍后重试";
        InvalidateRect(window, nullptr, FALSE);
#endif
    } else enterStack(item, record < folders);
}

void Launcher::enterStack(const AppEntry& item, bool folder)
{
    if (folder) {
        if (scope == Scope::Files && !trail.empty()) return;
        trail.push_back(item.source);
        refreshing = true;
        if (scope != Scope::Files) SetWindowTextW(search, L"");
        refreshing = false;
        rebuild();
        SetFocus(search);
    } else if (!trail.empty()) {
        const auto directoryPath = trail.back();
        close(true);
        if (!revealFile(directoryPath, item.source) && IsWindowVisible(owner))
            MessageBoxW(owner, L"此文件已变动或无法在资源管理器中定位。", L"琉境 · 文件夹堆栈", MB_ICONINFORMATION);
    }
}

#if defined(VITRA_L_STACKS)
void Launcher::replaceRoot()
{
    if (!browsing() || trail.size() != 1 || !stackPanel.unavailable || composing) return;
    const auto old = trail.front();
    auto draft = library;
    modal = true;
    const auto path = pickFolder(window, L"为断开的堆栈选择本地目录");
    modal = false;
    if (path.empty() || !visible()) return;
    if (!draft.replaceFolder(old, path)) {
        message = L"请选择未添加的本地目录，原引用已保留";
        InvalidateRect(window, nullptr, FALSE);
        return;
    }
    const auto prompt = L"将堆栈从\n" + old + L"\n改为\n" + path + L"\n\n仅更新引用，保留两处的文件。";
    modal = true;
    const auto answer = MessageBoxW(window, prompt.c_str(), L"琉境 · 确认更换目录",
                                    MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2);
    modal = false;
    if (answer != IDYES || !visible() || trail.size() != 1 || trail.front() != old) return;
    // On conflict commit reloads the latest library. Never retry a stale
    // replacement against a different revision or read the uncommitted path.
    trail.clear();
    if (!commit(std::move(draft))) return;
    rebuild();
    SetFocus(search);
}

void Launcher::readStack()
{
    using Result = launcher::StackPanel::View::Result;
    auto& state = stackPanel;
    if (!visible() || !browsing() || trail.empty() || refreshing || modal || composing) return;
    if (state.view.request) {
        if (auto batch = state.reader->take(state.view.request)) {
            const auto error = batch->error;
            const auto previous = results.empty() ? std::wstring{} : items[results[current]].source;
            const auto focus = GetFocus();
            const bool tile = focus && IsChild(window, focus) && GetDlgCtrlID(focus) >= firstTile;
            cancelPress(window);
            const auto result = state.view.accept(std::move(*batch), stack::Reader::batchSize, items);
            if (result == Result::Stale) return;
            if (result == Result::Failed || result == Result::Invalid || result == Result::Limited) {
                state.reader->cancel();
                state.pending.reset();
                state.unavailable = result == Result::Failed;
                message = result == Result::Limited ? L"仅查前 8,192 项 · 仅定位 · " + trail.back() : state.error(error);
            } else message.clear();
            // More rows in this request do not change the user's query.
            filterItems();
            if (!previous.empty()) {
                const auto it = std::find_if(results.begin(), results.end(),
                    [&](size_t i) { return items[i].source == previous; });
                if (it != results.end()) {
                    display(int(it - results.begin()));
                    if (tile) SetFocus(GetDlgItem(window, firstTile + current % grid.capacity()));
                } else {
                    state.pending.reset();
                    reselect = true;
                    SetFocus(search);
                }
            }
        }
    }
    const auto record = results.empty() ? items.size() : results[current];
    if (auto checked = state.takeSelection(trail, record, querySerial, scope == Scope::Files)) {
        if (checked->status != stack::Error::None) {
            state.cancel(window);
            state.unavailable = true;
            items.clear();
            message = state.error(checked->status);
            filter();
            return;
        }
        const auto& entry = checked->entry;
        enterStack({entry.name, entry.path}, entry.kind == stack::Kind::Folder);
        return;
    }
    if (!state.view.request && !state.pending) KillTimer(window, state.timer);
}
#endif

void Launcher::pageBy(int delta)
{
    if (results.empty() || renaming) return;
    const int pageIndex = current / grid.capacity();
    const int next = std::clamp(pageIndex + delta, 0, grid.pages(int(results.size())) - 1);
    if (next == pageIndex) return;
#if defined(VITRA_L_STACKS)
    stackPanel.pending.reset();
#endif
    reselect = false;
    const bool focused = GetDlgCtrlID(GetFocus()) >= firstTile;
    display(next * grid.capacity());
    if (focused && !(lifted && dragging)) SetFocus(GetDlgItem(window, firstTile));
}

bool Launcher::setLayout(std::optional<launcher::Layout> value, uint64_t completeCatalog,
                         launcher::Classifier classifier)
{
    if (visible() && page != Page::Grid) return false;
    if (visible() && !loading) {
        // The previous Writer and its preview expire immediately, including
        // the interval before Bar publishes the replacement entries.
        cancelPress(window, primaryId);
        lifted.reset();
        moving.reset();
        member.reset();
        openGroup.reset();
        if (renaming) {
            refreshing = true;
            SetWindowTextW(search, L"");
            refreshing = false;
            renaming = false;
        }
        const bool hadSelection = reselect || !results.empty();
        loading = true;
        organization.reset();
        catalog.clear();
        rebuild();
        reselect = hadSelection;
        SetFocus(search);
    }
    layoutCatalog = value ? completeCatalog : 0;
    categories = classifier;
    organization = std::move(value);
    return true;
}

bool Launcher::groupTile(size_t index) const
{
    return arranging() && !openGroup && index < organization->tiles().size() && organization->tiles()[index].folder;
}

void Launcher::showTiles(size_t focus)
{
    reselect = false;
    message.clear();
    serial += items.size() + 1;
    items = organization->entries(openGroup);
    results.resize(items.size());
    std::iota(results.begin(), results.end(), size_t{});
    display(int(focus));
    SetFocus(search);
}

void Launcher::filter()
{
    if (renaming) return;
    ++querySerial;
    cancelPress(window, primaryId);
    if (organized && !composing && filtered != (GetWindowTextLengthW(search) != 0)) {
        organization->cancelPreview();
        filtered = GetWindowTextLengthW(search) != 0;
        lifted.reset();
        moving.reset();
        member.reset();
        openGroup.reset();
        message.clear();
        serial += items.size() + 1;
        items = filtered ? catalog : organization->entries({});
    }
    filterItems();
}

void Launcher::editGrid(int action)
{
    if (!arranging() || results.empty() || composing) return;
    lifted.reset();
    auto& model = *organization;
    const auto at = results[current];
    size_t focus = at;
    bool ok = true;
    if (model.previewing()) {
        if (openGroup && (action == primaryId || action == VK_ESCAPE)) {
            focus = *openGroup;
        } else if (action == secondaryId || action == VK_ESCAPE) {
            model.cancelPreview();
        } else if (action == primaryId) {
            ok = model.applyPreview(layoutCatalog);
        } else return;
        openGroup.reset();
    } else if (action == categoryId && !openGroup && !moving && !renaming) {
        if (!model.preview(layoutCatalog, categories)) {
            message = L"没有可合组的未调整应用";
            InvalidateRect(window, nullptr, FALSE);
            return;
        }
        focus = 0;
    } else if (renaming) {
        if (action != primaryId && action != secondaryId) return;
        if (action == primaryId) {
            wchar_t title[129]{};
            GetWindowTextW(search, title, ARRAYSIZE(title));
            if (model.tiles()[at].name != title && !model.rename(at, title)) {
                message = L"名称需为 1–64 个字符，或配置已变化，请重试";
                InvalidateRect(window, nullptr, FALSE);
                return;
            }
        }
        SetWindowTextW(search, L"");
        renaming = false;
    } else if (moving) {
        if (action == VK_ESCAPE || (action == secondaryId && (member || groupTile(*moving)))) {
            focus = *moving;
            if (member) {
                openGroup = moving;
                focus = *member;
            }
        } else if (action == secondaryId || action == 'G') {
            if (member || groupTile(*moving)) return;
            ok = model.merge(*moving, at, model.newGroupId(), L"新分组");
            if (*moving < at) --focus;
        } else if (action == primaryId || action == 'M') {
            ok = member ? model.extract(*moving, *member, at) :
                 *moving == at || model.move(*moving, at);
        } else return;
        moving.reset();
        member.reset();
    } else if (action == primaryId || action == 'M') {
        if (openGroup) {
            member = at;
            moving = openGroup;
            focus = *openGroup;
            openGroup.reset();
        } else moving = at;
    } else if (openGroup && (action == secondaryId || action == VK_ESCAPE)) {
        focus = *openGroup;
        openGroup.reset();
    } else if (action == 'Z' || action == secondaryId) {
        if (!model.canUndo()) return;
        ok = model.undo();
        if (ok) openGroup.reset();
    } else if (action == 'U' && groupTile(at)) {
        ok = model.dissolve(at);
    } else if (action == VK_F2 && groupTile(at)) {
        message.clear();
        renaming = true;
        SetWindowTextW(search, model.tiles()[at].name.c_str());
        SendMessageW(search, EM_SETSEL, 0, -1);
        display(current);
        SetFocus(search);
        return;
    } else return;
    showTiles(focus);
    if (!ok) {
        message = L"布局未保存，按 F6 重新载入后重试";
        InvalidateRect(window, nullptr, FALSE);
    }
}

void Launcher::command(int id)
{
    if (composing || !IsWindowVisible(GetDlgItem(window, id))) return;
    if (id >= firstTile && id < firstTile + grid.capacity()) {
        choose(current / grid.capacity() * grid.capacity() + id - firstTile);
    } else if (id == closeId) close(true);
    else if (id == prevId || id == nextId) pageBy(id == nextId ? 1 : -1);
    else if (id == categoryId && arranging()) editGrid(id);
#if defined(VITRA_L_STACKS)
    else if (id == replaceId) replaceRoot();
#endif
    else if (id == primaryId || id == secondaryId) {
        if (arranging()) return editGrid(id);
        if (page == Page::Search) {
            if (id == secondaryId) changeScope(Scope::Files);
            else changeScope(scope == Scope::Apps ? Scope::Settings : Scope::Apps);
            return;
        }
        auto next = library;
        if (page == Page::Recent) {
            if (id == primaryId) next.tracking = !next.tracking;
            next.recent.clear();
        } else if (page == Page::Folders) {
            if (!trail.empty()) {
                if (id == primaryId) {
                    trail.pop_back();
                    refreshing = true;
                    SetWindowTextW(search, L"");
                    refreshing = false;
                }
                rebuild();
                SetFocus(search);
                return;
            }
            if (id == primaryId) {
                modal = true;
                auto path = pickFolder(window, L"添加一个本地文件夹到堆栈");
                modal = false;
                if (path.empty() || !visible()) return;
                if (!next.addFolder(path)) {
                    message = L"仅限不重复的本地文件夹，最多 12 个";
                    InvalidateRect(window, nullptr, FALSE);
                    return;
                }
            } else {
                if (results.empty()) return;
                next.folders.erase(next.folders.begin() + results[current]);
            }
        } else return;
        const bool privacy = page == Page::Recent && (id == secondaryId || !next.tracking);
        if (commit(std::move(next), privacy)) {
            refreshing = true;
            SetWindowTextW(search, L"");
            refreshing = false;
            rebuild();
            SetFocus(search);
        }
    }
}

bool Launcher::key(HWND child, WPARAM w, LPARAM l)
{
    if (composing || modal) return false;
    const int id = GetDlgCtrlID(child);
    const bool repeat = (l & (1LL << 30)) != 0;
    if (w == VK_F8) {
        if (!repeat && child == search) choose(current, true);
        else if (!repeat && id >= firstTile && id < firstTile + grid.capacity())
            choose(current / grid.capacity() * grid.capacity() + id - firstTile, true);
        return true;
    }
    if (arranging() && !results.empty()) {
        if (renaming && (w == VK_RETURN || w == VK_ESCAPE)) {
            if (!repeat) editGrid(w == VK_RETURN && id != secondaryId ? primaryId : secondaryId);
            return true;
        }
        if (renaming && w != VK_F4 && w != VK_F6 && w != VK_TAB) return false;
        if (w == VK_ESCAPE && (moving || openGroup || organization->previewing())) {
            if (!repeat) editGrid(VK_ESCAPE);
            return true;
        }
        if (w == VK_F2 || (GetKeyState(VK_CONTROL) < 0 && (w == 'M' || w == 'G' || w == 'Z' || w == 'U'))) {
            if (!repeat) editGrid(int(w));
            return true;
        }
    }
    if (w == VK_ESCAPE) { close(true); return true; }
    if (w == VK_F4 || w == VK_F6) {
        if (!repeat) {
            // The Dock can replace a grid in place without losing its query.
            // An owner without an indexer still gets the close/reopen path.
            if (w == VK_F6 && canRefreshGrid() && SendMessageW(owner, refreshGrid, 0, 0)) return true;
            close(true);
            SendMessageW(owner, WM_KEYDOWN, w, l);
        }
        return true;
    }
    if (w == VK_TAB) {
        const auto next = GetNextDlgTabItem(window, child, GetKeyState(VK_SHIFT) < 0);
        if (next) SetFocus(next);
        return true;
    }
    if (w == VK_RETURN) {
        if (!repeat) {
            if (child == search) {
                if (!reselect) choose(current);
            } else command(id);
        }
        return true;
    }
    if (w == 'F' && GetKeyState(VK_CONTROL) < 0) {
        SetFocus(search);
        SendMessageW(search, EM_SETSEL, 0, -1);
        return true;
    }
    if (w == VK_NEXT || w == VK_PRIOR) { pageBy(w == VK_NEXT ? 1 : -1); return true; }
    if (w == VK_BACK && (child != search || !GetWindowTextLengthW(search)) &&
        browsing() && !trail.empty()) {
        command(scope == Scope::Files ? secondaryId : primaryId);
        return true;
    }
    if (w < VK_LEFT || w > VK_DOWN || results.empty()) return false;
    if (child == search && (w == VK_LEFT || w == VK_RIGHT) && GetWindowTextLengthW(search)) return false;
    if (child != search && id < firstTile) return false;
#if defined(VITRA_L_STACKS)
    if (stackPanel.bottomUp && (w == VK_UP || w == VK_DOWN)) w = w == VK_UP ? VK_DOWN : VK_UP;
#endif
    const int next = grid.move(current, int(results.size()), (w == VK_RIGHT) - (w == VK_LEFT),
                                (w == VK_DOWN) - (w == VK_UP));
    if (next != current || reselect) {
#if defined(VITRA_L_STACKS)
        stackPanel.pending.reset();
#endif
        reselect = false;
        display(next);
    }
    if (child != search) SetFocus(GetDlgItem(window, firstTile + current % grid.capacity()));
    return true;
}

bool Launcher::gridMouse(HWND child, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == WM_CANCELMODE || msg == WM_CAPTURECHANGED) lifted.reset();
    if (!arranging() || organization->previewing() || openGroup || moving || composing || renaming || refreshing ||
        GetDlgCtrlID(child) < firstTile) return false;
    POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    MapWindowPoints(child, window, &point, 1);
    if (msg == WM_LBUTTONDOWN) {
        lifted = size_t(current / grid.capacity() * grid.capacity() + GetDlgCtrlID(child) - firstTile);
        dragging = false;
        dragStart = point;
    } else if (lifted && GetCapture() == child) {
        if (msg == WM_MOUSEMOVE && (w & MK_LBUTTON) &&
            (std::abs(point.x - dragStart.x) >= GetSystemMetrics(SM_CXDRAG) ||
             std::abs(point.y - dragStart.y) >= GetSystemMetrics(SM_CYDRAG))) dragging = true;
        if (msg == WM_LBUTTONUP && dragging) {
            const auto from = *lifted;
            lifted.reset();
            SendMessageW(child, WM_CANCELMODE, 0, 0);
            const auto hit = ChildWindowFromPointEx(window, point, CWP_SKIPINVISIBLE | CWP_SKIPDISABLED);
            const int slot = hit ? GetDlgCtrlID(hit) - firstTile : -1;
            const int target = current / grid.capacity() * grid.capacity() + slot;
            if (slot >= 0 && slot < grid.capacity() && target < int(results.size()) &&
                from < results.size() && from != size_t(target) && (!(w & MK_CONTROL) || !groupTile(from))) {
                moving = from;
                current = target;
                editGrid(w & MK_CONTROL ? secondaryId : primaryId);
            }
            return true;
        }
    }
    return false;
}

LRESULT CALLBACK Launcher::childProc(HWND child, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data)
{
    auto& panel = *reinterpret_cast<Launcher*>(data);
    // Do not transfer focus on a press that began during composition. The
    // resulting IME_END could otherwise turn its release into a fresh click.
    if (panel.composing && child != panel.search && GetDlgCtrlID(child) != closeId &&
        (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK ||
         (msg == WM_KEYDOWN && (w == VK_SPACE || w == VK_RETURN)))) return 0;
    if (child == panel.search && msg == WM_IME_STARTCOMPOSITION) {
        panel.composing = true;
#if defined(VITRA_L_STACKS)
        panel.stackPanel.pending.reset();
#endif
        cancelPress(panel.window, primaryId);
    }
    if (child == panel.search && msg == WM_IME_ENDCOMPOSITION) {
        const auto result = DefSubclassProc(child, msg, w, l);
        panel.composing = false;
        wchar_t query[129]{};
        GetWindowTextW(child, query, ARRAYSIZE(query));
        if (panel.visible() && !panel.refreshing && query != panel.committed) panel.filter();
        return result;
    }
    if (msg == WM_KEYDOWN && panel.visible() && panel.key(child, w, l)) return 0;
    if (msg == WM_CHAR && !panel.composing && (w == VK_RETURN || w == VK_ESCAPE || w == VK_TAB)) return 0;
    if (msg == WM_MOUSEWHEEL) return SendMessageW(panel.window, msg, w, l);
    if ((msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP || msg == WM_MOUSEMOVE ||
         msg == WM_CANCELMODE || msg == WM_CAPTURECHANGED) && panel.gridMouse(child, msg, w, l)) return 0;
    if (msg == WM_SETFOCUS && GetDlgCtrlID(child) >= firstTile && panel.visible() && !panel.refreshing) {
        if (panel.renaming) return DefSubclassProc(child, msg, w, l);
        const auto index = panel.current / panel.grid.capacity() * panel.grid.capacity() + GetDlgCtrlID(child) - firstTile;
        if (index != panel.current && index < int(panel.results.size())) {
#if defined(VITRA_L_STACKS)
            panel.stackPanel.pending.reset();
#endif
            const int previous = panel.current;
            panel.current = index;
            InvalidateRect(GetDlgItem(panel.window, firstTile + previous % panel.grid.capacity()), nullptr, FALSE);
            InvalidateRect(panel.window, nullptr, FALSE);
        }
    }
    return DefSubclassProc(child, msg, w, l);
}

LRESULT CALLBACK Launcher::proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == WM_NCCREATE) {
        auto create = reinterpret_cast<CREATESTRUCTW*>(l);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    const auto panel = reinterpret_cast<Launcher*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!panel) return DefWindowProcW(hwnd, msg, w, l);
    auto& p = *panel;
    switch (msg) {
    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        p.window = p.search = nullptr;
        break;
    case WM_ERASEBKGND: return 1;
    case WM_CLOSE: p.close(true); return 0;
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE && p.visible() && !p.modal) p.close();
        return 0;
    case WM_MOUSEWHEEL:
        if (p.composing || p.modal) return 0;
        p.wheel += GET_WHEEL_DELTA_WPARAM(w);
        if (const auto steps = p.wheel / WHEEL_DELTA) p.pageBy(-steps);
        p.wheel %= WHEEL_DELTA;
        return 0;
#if defined(VITRA_L_STACKS)
    case WM_TIMER:
        if (w == launcher::StackPanel::timer) p.readStack();
        return 0;
#endif
    case WM_COMMAND:
#if defined(VITRA_L_STACKS)
        if (LOWORD(w) == queryId && HIWORD(w) == EN_CHANGE) p.stackPanel.pending.reset();
#endif
        if (!p.visible() || p.refreshing || p.modal) return 0;
        if (LOWORD(w) == queryId && HIWORD(w) == EN_CHANGE && !p.composing) p.filter();
        else if (HIWORD(w) == BN_CLICKED && l && GetDlgItem(hwnd, LOWORD(w)) == reinterpret_cast<HWND>(l))
            p.command(LOWORD(w));
        return 0;
    case WM_CTLCOLOREDIT: {
        const auto dc = reinterpret_cast<HDC>(w);
        const auto& colors = theme::colors();
        SetTextColor(dc, colors.text);
        SetBkColor(dc, colors.card);
        SetDCBrushColor(dc, colors.card);
        return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
    }
    case WM_DRAWITEM:
        if (l) p.draw(*reinterpret_cast<const DRAWITEMSTRUCT*>(l));
        return TRUE;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        const auto dc = BeginPaint(hwnd, &ps);
        p.paint(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case IconCache::ready:
        if (p.visible()) {
            p.icons.update(p.sources, p.iconSize, GetTickCount64());
            const int first = p.current / p.grid.capacity() * p.grid.capacity();
            for (int i = 0; i < p.grid.capacity() && first + i < int(p.results.size()); ++i)
                InvalidateRect(GetDlgItem(hwnd, firstTile + i), nullptr, FALSE);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

} // namespace vitra::dock
