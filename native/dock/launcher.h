#pragma once

#include "app_index.h"
#include "launcher/layout.h"
#include "icon_pack.h"

#if __has_include("shell_tools/directory.h") && __has_include("shell_tools/stack_layout.h")
#define VITRA_L_STACKS 1
#include "launcher/stack_panel.h"
#endif

#include <filesystem>
#include <span>
#include <string_view>
#include <utility>

namespace vitra::dock {

namespace launcher {
enum class Page { Grid, Search, Folders, Recent };
enum class SettingsPage { Material, Dock };

struct Grid {
    int columns, rows;
    int capacity() const { return columns * rows; }
    int pages(int count) const;
    int move(int index, int count, int dx, int dy) const;
};

// History contains keys, never arguments, window titles or commands. A key
// must match a current catalog entry before it can become a launcher button.
struct Library {
    static constexpr size_t maxFolders = 12, maxRecent = 16;
    bool tracking{};
    std::vector<std::wstring> folders, recent;
    std::wstring pictures;
    bool remember(const std::wstring& key);
    bool addFolder(std::wstring path);
    bool replaceFolder(const std::wstring& expected, std::wstring path);
    bool save(const std::filesystem::path& directory);
    static std::optional<Library> load(const std::filesystem::path& directory);

private:
    // Exact DPAPI bytes when read. A copied draft keeps its original revision.
    std::vector<uint8_t> revision;
};

// Native adapter for I's single synchronous call. All views expire on return.
// Pass only labels and NLS evidence to Rust, never commands or launch sources.
enum class Local { Miss, Exact, Prefix, Contains };
struct Candidate { std::wstring_view label; Local local; };
enum class Reason { Exact, Prefix, Word, Initials, Alias, Contains, Subsequence, Transposed };
struct Hit { size_t index; Reason reason; };
struct Batch {
    uint64_t catalog, query;
    std::vector<Hit> hits;
};
using Ranker = std::optional<Batch> (*)(uint64_t catalog, uint64_t query, std::wstring_view text,
                                       std::wstring_view locale, std::span<const Candidate> apps);
std::vector<size_t> matches(std::span<const AppEntry> apps, const std::wstring& text,
                            Ranker rank = nullptr, uint64_t catalog = 0, uint64_t query = 0);
std::wstring builtin(uint64_t id);
}

// The shell index remains owned by Bar. Each panel uses a copy of the visible
// app list, so an asynchronous refresh cannot change a pending launch target.
class Launcher {
public:
    static constexpr UINT selected = WM_APP + 58;
    static constexpr UINT customizeIcon = WM_APP + 62;
    static constexpr UINT settingsRequested = WM_APP + 75;
    static constexpr UINT refreshGrid = WM_APP + 77;
    using Page = launcher::Page;
    ~Launcher();
    bool create(HWND parent, std::filesystem::path profile);
    // Install a validated layout before opening a grid. On a visible grid
    // this revokes the previous view until update() supplies matching entries.
    // Pass nullopt when a scan starts or completeness is lost.
    // A nonzero generation attests to a complete S4 snapshot for this grid.
    bool setLayout(std::optional<launcher::Layout> value, uint64_t completeCatalog = 0,
                   launcher::Classifier classifier = launcher::classify);
    bool needsLayout() const { return loading && page == Page::Grid; }
    bool canRefreshGrid() const { return visible() && page == Page::Grid && !composing && !modal && !refreshing; }
    HWND handle() const { return window; }
    bool visible() const { return window && IsWindowVisible(window); }
    bool show(Page page, float scale, std::vector<AppEntry> entries, bool loading);
    void update(std::vector<AppEntry> entries);
    void setRanker(launcher::Ranker value) { ranker = value; }
    void close(bool refocus = false);
    void stop();
    bool choosePack();
    IconPack& pack() { return pictures; }
    const IconPack& pack() const { return pictures; }
    bool remember(const std::wstring& source);
    std::optional<AppEntry> take() { return std::exchange(choice, std::nullopt); }
    std::optional<launcher::SettingsPage> takeSettings() { return std::exchange(setting, std::nullopt); }

private:
    HWND owner{}, window{}, search{};
    HFONT font{};
    IconPack pictures;
    IconCache icons{loadDecoratedIcon};
    launcher::Library library;
    std::optional<launcher::Layout> organization;
    uint64_t layoutCatalog{};
    launcher::Classifier categories{};
    std::optional<size_t> openGroup, moving, member;
    std::optional<size_t> lifted;
    POINT dragStart{};
    bool dragging{};
    bool gridMouse(HWND child, UINT msg, WPARAM w, LPARAM l);
    bool organized{}, filtered{}, renaming{};
    bool arranging() const { return organized && !filtered; }
    bool groupTile(size_t index) const;
    void showTiles(size_t focus);
    void editGrid(int action);
    void filterItems();
    std::filesystem::path directory;
    std::optional<AppEntry> choice;
    std::optional<launcher::SettingsPage> setting;
    enum class Scope { Apps, Settings, Files };
    Scope scope{};
    bool browsing() const { return page == Page::Folders || scope == Scope::Files; }
    void changeScope(Scope next);
    Page page{};
    launcher::Grid grid{1, 1};
#if defined(VITRA_L_STACKS)
    launcher::Grid defaultGrid{1, 1};
    launcher::StackPanel stackPanel;
    void readStack();
    void replaceRoot();
#endif
    std::vector<AppEntry> catalog, items;
    std::vector<size_t> results;
    std::vector<std::wstring> trail;
    std::vector<IconSource> sources;
    size_t folders{};
    std::wstring message, committed, answerText;
    launcher::Ranker ranker{};
    uint64_t querySerial{};
    int current{}, width{}, height{}, iconSize{}, wheel{};
    float scale{1.f};
    bool loading{}, modal{}, refreshing{}, composing{}, reselect{};
    uint64_t serial{};
    int px(int value) const;
    bool reload();
    bool commit(launcher::Library next, bool privacy = false);
    void rebuild();
    void filter();
    void display(int index);
    void command(int id);
    void draw(const DRAWITEMSTRUCT& item) const;
    void paint(HDC dc) const;
    void choose(int index, bool customize = false);
    void enterStack(const AppEntry& item, bool folder);
    void pageBy(int delta);
    bool key(HWND child, WPARAM w, LPARAM l);
    static LRESULT CALLBACK childProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
};

} // namespace vitra::dock
