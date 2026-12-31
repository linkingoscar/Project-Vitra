#pragma once

#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

namespace vitra::dock {

enum class Action { Window, Pin, New, Apps, Browse, Index, Refresh, Select, Running, Clear, Frost, Pause, Focus, Quit, More, Previous };
struct Row {
    std::wstring text;
    Action action;
    uint64_t value{};
};

// The same owned, excluded HWND serves the window picker, app list and tray.
class Menu {
public:
    static constexpr UINT selected = WM_APP + 31;
    static constexpr UINT dismissed = WM_APP + 34;
    HWND window{};
    int anchor{};
    bool create(HWND owner);
    void show(std::vector<Row> list, int x, int bottom, RECT work, float dpi);
    void close(bool returnFocus = false);
    Row chosen{};

private:
    HWND owner{};
    std::vector<Row> rows;
    int current{}, offset{}, shown{}, line{}, pad{};
    HFONT font{};
    void paint();
    void move(int delta);
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
};

} // namespace vitra::dock
