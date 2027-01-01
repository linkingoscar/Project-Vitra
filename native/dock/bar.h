#pragma once
#include "art.h"
#include "atrium/taskbar_volume_gesture.h"
#include "lume_frame_clock.h"
#include "app_index.h"
#include "catalog.h"
#include "preview_snapshot.h"
#include "window_effects.h"
#include "drop.h"
#include "icons.h"
#include "launcher.h"
#include "menu.h"
#include "tray.h"
#include "tray_organizer.h"
#include "geometry.h"
#include "host.h"
#include "material_editor.h"
#include "../e15/u/dock_move.h"

#include <functional>
#include <future>

namespace vitra::dock {
class Displays;

// Lives on the desktop STA. The transparent, click-through art can lift above
// the glass without enlarging its input region or the capture surface.
class Bar {
public:
    static constexpr UINT relayout = WM_APP + 32;
    static constexpr UINT reveal = WM_APP + 41;
    static constexpr UINT changeVisibility = WM_APP + 52;
    static constexpr UINT configureDisplays = WM_APP + 53;
    static constexpr UINT visibilityFrame = WM_APP + 74;
    Bar(VgHost& controller, HWND owner, const MaterialEditor& center, const Displays& group, Tray::Notify notify)
        : host(controller), input(owner), settingsCenter(center), displays(group), tray(notify) {}
    ~Bar();
    bool create();
    bool setStyle(const VgDockStyle& style, bool preview = false);
    void layout(Geometry& g, RECT work, float scale);
    bool show();
    void hide(bool keepIcons = false);
    bool interacting() const;
    bool focusFromLaunch();
    static constexpr UINT openDesktop = WM_APP + 91, restoreWindows = WM_APP + 92;
    void desktopRoutes(std::function<bool()> revealTray) { trayAccess = std::move(revealTray); }
    bool trayReady() const { return tray.ready(); }
    bool trayOpen() const { return IsWindowVisible(menu.window) && menu.hasTrayRows(); }
    void openTray() { perform({L"", Action::Tray}); }
    void notice(const wchar_t* text);
    void groupStatus(const std::wstring& text) {
        tray.groupStatus(text);
        if (!text.empty()) notice(text.c_str());
    }
    void status(bool live, bool frost, const wchar_t* message = nullptr);
    // pause() publishes status after cancelling and hiding the capture.
    // Never wait on Explorer before the local stop.
    void presentation(bool active)
    {
        presenting = active;
        if (active) { cancelEffects(); launcherPanel.close(); }
    }
    bool protect(DWORD affinity);
    bool excluded() const;
    bool sync(bool poll);
    DWORD motionWait(DWORD idleWait, bool interactive);
    bool setOpacity(BYTE value);
    bool reducedMotion() const { return reduced; }
    void cancelEffects();
    void cancelActions();
    void isolateProfile(bool value);
    std::optional<launcher::SettingsPage> takeSettings()
    {
        auto page = launcherPanel.takeSettings();
        return !dialog && toolAllowed(actionEpoch) ? page : std::nullopt;
    }
    void visibilityFrames(bool active) { fading = active; }
    void windowsChanged() { nextScan = 0; }
    void windowDestroyed(HWND window) noexcept { catalog.retire(window); }
    void eventsActive(bool active) { scanInterval = active ? 5000 : 1000; }
    std::optional<LRESULT> handle(UINT msg, WPARAM w, LPARAM l, bool interactive);

private:
    VgHost& host;
    HWND input{}, overlay{}, priorForeground{};
    const MaterialEditor& settingsCenter;
    const Displays& displays;
    HWND aboveIcons() const { return settingsCenter.visible() ? settingsCenter.handle() : HWND_TOPMOST; }
    struct PendingCycle { uint64_t app; HWND foreground; ULONGLONG expires; };
    std::optional<PendingCycle> pending;
    Menu menu;
    Launcher launcherPanel;
    Tray tray;
    TrayOrganizer organizer;
    std::function<bool()> trayAccess;
    e15::u::DockMove movePins;
    PinDrop drop;
    Catalog catalog;
    WindowEffects effects;
    PreviewSnapshot previewSession;
    struct MinimizeFlight {
        WindowEffects::Restore target;
        int slot;
        unsigned edge;
        RECT tile, panel;
        bool reversing{};
    };
    std::optional<MinimizeFlight> flight;
    uint64_t previewSerial{};
    uint64_t hoverApp{}, hoverDue{}, effectDue{};
    uint32_t behavior{};
    UINT shellHook{};
    std::map<uint64_t, uint64_t> alerts;
    RECT screenTile(int index) const;
    bool effectsAllowed() const;
    bool previewWindows(int index, bool keyboard);
    bool openPreview(int index, PreviewSnapshot snapshot, bool keyboard);
    void refreshPreview(const std::vector<Window>& windows);
    int previewIndex() const;
    bool sameAnchor(const MinimizeFlight& motion) const;
    bool restoreFlight(int index);
    bool beginRestore(const IconSource& source);
    void activateWindow(uint64_t token, const PreviewSnapshot* preview = nullptr,
                        const MinimizeFlight* restore = nullptr, HWND recipient = nullptr);
    void tickEffects();
    VgDockScene scene{};
    VgDockInventory last{sizeof(VgDockInventory), VG_DOCK_VERSION};
    IconCache icons{loadDecoratedIcon};
    std::map<uint64_t, Launch> pins;
    using ToolReply = std::function<void(Bar&)>;
    std::atomic<bool> cancelTool{};
    std::future<ToolReply> tool;
    uint64_t actionEpoch{}, toolEpoch{};
    void runTool(std::function<ToolReply()> task);
    void finishTool();
    bool actionCurrent(uint64_t generation) const;
    bool toolAllowed(uint64_t generation) const;
    void repairPin(uint64_t id, std::wstring source = {});
    void reviewRepair(uint64_t id, const Launch& before, const Launch& after, const wchar_t* evidence,
                      bool verifyCatalog = false);
    void editIcon(uint64_t id, Action action);
    void commitIcon(IconPack next);
    std::wstring iconKey(uint64_t id) const;
    static bool packPin(uint64_t id, const Launch& app, VgDockPin& data);
    uint64_t adding{};
    std::thread indexer;
    std::atomic<bool> stopping{}, cancelIndex{}, indexDone{};
    IndexSnapshot pendingIndex;
    WPARAM indexGeneration{};
    uint64_t layoutGeneration{};
    bool indexed{}, completeIndex{};
    std::vector<AppEntry> entries;
    bool listing{}, dialog{}, deferredLayout{};
    bool profileBlocked{};
    Art art;
    int start{}, slots{1}, requestedPage{-1};
    float dpi{1.f};
    float decodeSize{DockMetrics{}.peak()};
    ULONG_PTR gdiplus{};
    HDC dc{};
    HBITMAP bitmap{};
    HGDIOBJ original{};
    void* pixels{};
    SIZE size{};
    RECT lastLayer{};
    BYTE opacity{255};
    bool fading{}, inputChanged{};
    ULONGLONG until{}, nextScan{};
    double frame{}, lastTick{}, period{1. / 60.};
    HMONITOR clockDisplay{};
    lume::platform::windows::FrameClock clock;
    atrium::TaskbarVolumeWheel pageWheel;
    std::optional<double> pointerX;
    UINT scanInterval{1000};
    bool animating{}, reduced{}, clockFailed{}, tracking{}, presenting{};
    int count() const { return int(art.tiles.size()); }
    int hit(LPARAM l) const;
    bool pinned(uint64_t app) const;
    std::vector<Window> scan();
    void observe() const;
    void bindPins();
    void startIndex(bool refresh = false);
    void finishIndex();
    void publishLauncher();
    std::vector<AppEntry> launcherItems() const;
    void prepareLayout(std::span<const AppEntry> items);
    void openLauncher(Launcher::Page page);
    void launchSelection(AppEntry selected);
    void recordLaunch(const std::wstring& source);
    void appList();
    void addPin(const std::wstring& source, const std::wstring& windowModel = {});
    void browse();
    bool refreshIcons();
    void toggleDisplays() { PostMessageW(input, configureDisplays, 0, 0); }
    void openIconPack();
    void undoPins() {
        if (adding) notice(L"正在保存固定应用，请稍后再撤销");
        else edit(VG_DOCK_UNDO);
    }
    void minimize(uint64_t window, int index);
    bool attentionFor(const VgDockItem& item) const;
    void edit(uint32_t code);
    void page(int direction);
    void choose(int index, bool context, bool retry = false);
    void popup(std::vector<Row> rows, int index, std::optional<POINT> at = {});
    void perform(Row row);
    void settings(std::optional<POINT> at = {});
    void target(int hover, int focus, std::optional<double> pointer = {});
    void motionPreference();
    void scheduleMotion();
    void stepMotion(double now);
    bool needsFrames() const { return animating || fading || effects.animating(); }
    void advanceFrame(double now);
    bool upload(RECT layer, const RECT* dirty = nullptr);
    bool draw(bool motionOnly = false);
};

} // namespace vitra::dock
