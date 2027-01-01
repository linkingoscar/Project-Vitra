#pragma once
#include "menu_layout.h"

#include <windows.h>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace vitra::dock {

enum class Action { Window, Pin, New, Apps, Browse, Index, Refresh, Select, Running, Clear, Frost, Pause,
                    Focus, Quit, More, Previous, Visibility, Tray, Settings, MaterialEditor, UndoMaterial,
                    Presentation, RetryGlass, Launchpad, Spotlight, Folders, Recents, Displays,
                    IconPack, UndoPins, Minimize, RebindDisplay, Repair, ChooseIcon, RestoreIcon, UndoIcon,
                    DesktopCenter, RestoreWindows };
struct Row {
    std::wstring text;
    Action action;
    uint64_t value{};
    bool enabled{true};
};

// The same owned, excluded HWND serves the window picker, app list and tray.
class Menu {
public:
    static constexpr UINT selected = WM_APP + 31;
    static constexpr UINT dismissed = WM_APP + 34;
    HWND window{};
    int anchor{};
    bool create(HWND owner);
    void show(std::vector<Row> items, int x, int y, RECT work, float dpi,
              std::optional<lume_dock::Edge> dockEdge = {});
    void close(bool returnFocus = false);
    bool hasTrayRows() const;
    // Like Launcher::take, a choice exists only during synchronous dispatch.
    std::optional<Row> take(WPARAM ticket)
    {
        if (!ticket || ticket != opening || !choice || !choice->enabled) return {};
        return std::exchange(choice, std::nullopt);
    }

private:
    HWND owner{};
    WPARAM opening{};
    std::optional<Row> choice;
    std::vector<Row> rows;
    menu_layout::List list;
    int pad{}, pressed{-1}, pointerY{-1};
    bool reduced{};
    std::wstring prefix;
    ULONGLONG typed{};
    HFONT font{};
    void paint(HDC dc, RECT r) const;
    void select(int index, int step = 1);
    void page(int step);
    void type(wchar_t key);
    void animate(bool moving);
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
};

} // namespace vitra::dock
