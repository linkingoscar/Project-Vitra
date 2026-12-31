#pragma once

#include "app_index.h"
#include "launcher/layout.h"
#include "icon_pack.h"

#include <filesystem>
#include <span>
#include <utility>

namespace vitra::dock {

namespace launcher {
enum class Page { Grid, Search, Folders, Recent };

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
    bool save(const std::filesystem::path& directory);
    static std::optional<Library> load(const std::filesystem::path& directory);

private:
    // Exact DPAPI bytes when read. A copied draft keeps its original revision.
    std::vector<uint8_t> revision;
};

std::vector<size_t> matches(std::span<const AppEntry> apps, const std::wstring& text);
std::wstring builtin(uint64_t id);
}

// The shell index remains owned by Bar. Each panel uses a copy of the visible
// app list, so an asynchronous refresh cannot change a pending launch target.
class Launcher {
public:
    static constexpr UINT selected = WM_APP + 58;
    using Page = launcher::Page;
    ~Launcher();
    bool create(HWND parent, std::filesystem::path profile);
    // Install a validated layout (including the revision-aware writer)
    // before opening a grid. Omission preserves the original launcher.
    bool setLayout(std::optional<launcher::Layout> value);
    HWND handle() const { return window; }
    bool visible() const { return window && IsWindowVisible(window); }
    bool show(Page page, float scale, std::vector<AppEntry> entries, bool loading);
    void update(std::vector<AppEntry> entries);
    void close(bool refocus = false);
    void stop() { icons.stop(); }
    bool choosePack();
    const IconPack& pack() const { return pictures; }
    bool remember(const std::wstring& source);
    std::optional<AppEntry> take() { return std::exchange(choice, std::nullopt); }

private:
    HWND owner{}, window{}, search{};
    HFONT font{};
    IconPack pictures;
    IconCache icons{loadDecoratedIcon};
    launcher::Library library;
    std::optional<launcher::Layout> organization;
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
    Page page{};
    launcher::Grid grid{1, 1};
    std::vector<AppEntry> catalog, items;
    std::vector<size_t> results;
    std::vector<std::wstring> trail;
    std::vector<IconSource> sources;
    size_t folders{};
    std::wstring message;
    int current{}, width{}, height{}, iconSize{}, wheel{};
    float scale{1.f};
    bool loading{}, modal{}, refreshing{}, composing{};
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
    void choose(int index);
    void pageBy(int delta);
    bool key(HWND child, WPARAM w, LPARAM l);
    static LRESULT CALLBACK childProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
};

} // namespace vitra::dock
