#pragma once
#include "lume_snap_geometry.h"
#include "zen_widget.h"
#include <filesystem>

namespace vitra::clock_sample {
struct Area {
    HMONITOR monitor{};
    RECT work{};
    UINT dpi{};
};

RECT fit(POINT center, int percent, const Area& area);

class Placement {
public:
    RECT move(RECT proposed, const Area& area);
    void reset() { snap = {}; monitor = nullptr; }
private:
    lume::widget::SnapState snap{};
    HMONITOR monitor{};
};

class Clock {
public:
    explicit Clock(const std::filesystem::path& directory);
    Clock(const Clock&) = delete;
    Clock& operator=(const Clock&) = delete;
    ~Clock();
    HWND open();
    bool ticking() const { return timer != 0; }
    bool saved() const { return committed; }
private:
    struct Pose {
        zen::PositionDip center{};
        int percent{100};
        wchar_t device[CCHDEVICENAME]{}; // placement hint only
    } pose;
    std::filesystem::path file, temporary;
    HWND window{};
    Placement placement;
    std::optional<zen::CornerDrag> drag;
    UINT_PTR timer{};
    bool shown{}, committed{};
    SYSTEMTIME time{};
    void refresh();
    void paint(HDC dc) const;
    void remember();
    bool load();
    bool save() const;
    void place(POINT center, int percent, const Area& area);
    LRESULT message(UINT msg, WPARAM w, LPARAM l);
    static LRESULT CALLBACK dispatch(HWND hwnd, UINT msg, WPARAM w, LPARAM l);
};
} // namespace vitra::clock_sample
