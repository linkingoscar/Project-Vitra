#pragma once
#include "art.h"
#include "app_index.h"
#include "catalog.h"
#include "drop.h"
#include "icons.h"
#include "menu.h"
#include "tray.h"
#include "geometry.h"
#include "host.h"

namespace vitra::dock {

// Lives on the desktop STA. The transparent, click-through art can lift above
// the glass without enlarging its input region or the capture surface.
class Bar {
public:
    static constexpr UINT relayout = WM_APP + 32;
    Bar(VgHost& controller, HWND owner) : host(controller), input(owner) {}
    ~Bar();
    bool create();
    void layout(Geometry& g, RECT work, float scale);
    bool show();
    void hide();
    void status(bool live, bool frost, const wchar_t* message = nullptr);
    bool protect(DWORD affinity);
    bool excluded() const;
    bool sync(bool poll);
    void windowsChanged() { nextScan = 0; }
    void eventsActive(bool active) { scanInterval = active ? 5000 : 1000; }
    std::optional<LRESULT> handle(UINT msg, WPARAM w, LPARAM l, bool interactive);

private:
    VgHost& host;
    HWND input{}, overlay{};
    Menu menu;
    Tray tray;
    PinDrop drop;
    Catalog catalog;
    VgDockScene scene{};
    VgDockInventory last{sizeof(VgDockInventory), VG_DOCK_VERSION};
    IconCache icons;
    std::map<uint64_t, Launch> pins;
    uint64_t adding{};
    std::thread indexer;
    std::atomic<bool> stopping{}, indexed{};
    std::vector<AppEntry> entries;
    bool listing{}, dialog{};
    Art art;
    int start{}, slots{1};
    float dpi{1.f};
    ULONG_PTR gdiplus{};
    HDC dc{};
    HBITMAP bitmap{};
    HGDIOBJ original{};
    void* pixels{};
    SIZE size{};
    ULONGLONG frame{}, until{}, nextScan{};
    UINT scanInterval{1000};
    bool animating{}, reduced{};
    int count() const { return int(art.tiles.size()); }
    int hit(LPARAM l) const;
    bool pinned(uint64_t app) const;
    void scan();
    void bindPins();
    void appList();
    void addPin(const std::wstring& source, const std::wstring& windowModel = {});
    void browse();
    bool refreshIcons();
    void edit(uint32_t code);
    void page(int direction);
    void choose(int index, bool context);
    void popup(std::vector<Row> rows, int index, std::optional<POINT> at = {});
    void perform(Row row);
    void settings(std::optional<POINT> at = {});
    void animate();
    void target(int hover, int focus);
    bool draw();
    void notice(const wchar_t* text);
};

} // namespace vitra::dock
