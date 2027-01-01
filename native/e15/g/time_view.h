#pragma once

#include "host/geometry.h"
#include "dock/theme.h"
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace vitra::e15::g {

using Date = std::chrono::year_month_day;
struct Reading { SYSTEMTIME local{}, utc{}; };
struct Wake { UINT_PTR token{}; unsigned delayMs{}; };

// UI thread. The host replaces its one outstanding wake, cancelling on {}.
// Do not reenter from replaceWake. Feed and host outlive their consumers.
struct TimeHost {
    virtual Reading read() const;
    virtual void replaceWake(Wake wake) = 0;
protected:
    ~TimeHost() = default;
};

class TimeFeed final {
public:
    explicit TimeFeed(TimeHost& owner) : host(owner) {}
    TimeFeed(const TimeFeed&) = delete;
    TimeFeed& operator=(const TimeFeed&) = delete;
    bool tick(UINT_PTR token);
    void refresh(); // WM_TIMECHANGE, time zone change or resume
    unsigned subscriptions() const { return count; }
private:
    friend class TimeView;
    void demand(int users, int seconds);
    TimeHost& host;
    unsigned count{}, fast{};
    UINT_PTR generation{};
    Reading current{};
};

enum class Role { TopBar, Clock, Popup, Calendar };
struct Preferences {
    bool twelveHour{}, seconds{};
    unsigned firstWeekday{1}; // Sunday = 0
    std::optional<int> utcMinutes; // empty follows the host's local zone
    bool operator==(const Preferences&) const = default;
};

enum class Part { None, Open, Hours, Seconds, Previous, Next, Day, Today, Pin, Close };
struct Hit {
    Part part{};
    Date date{};
    bool operator==(const Hit&) const = default;
};
enum class Response { Ignored, Changed, InvalidDate, OpenCalendar, PinCalendar, Close };

// Geometry.area is the owner's confirmed work rectangle, in the same physical
// coordinate system as panel. Mouse and pixel buffer coordinates are panel-local.
struct Face {
    Geometry geometry{};
    bool confirmed{};
    bool fits(Role role) const;
    bool contains(POINT local) const;
};

class TimeView final {
public:
    TimeView(TimeFeed& source, Role role);
    TimeView(const TimeView&) = delete;
    TimeView& operator=(const TimeView&) = delete;
    ~TimeView() { show(false); }

    void show(bool visible); // false for hidden, minimized and suspended
    bool configure(Preferences next);
    Preferences preferences() const { return prefs; }
    bool takeChange(); // consume after a wake/input, before invalidating this view
    Date today() const;
    Date selection() const;
    std::array<Date, 42> grid() const;
    std::wstring digits() const;
    std::wstring dateLabel() const; // same reading for desktop and top-bar snapshots
    std::wstring name(Hit item) const;
    Hit focus() const;

    Hit hit(const Face& face, POINT local) const;
    Response click(const Face& face, POINT local);
    Response key(WPARAM vk, bool shift = false);
    Response select(Date date);

    // GDI+ must already be active. The caller owns a tight premultiplied
    // BGRA layer for this panel. Set overGlass only after a successful, still
    // current Lens submission. No HWND, bitmap or graphics context is kept.
    bool paint(std::span<std::uint32_t> layer, const Face& face, bool focused,
               const theme::Colors& colors = theme::colors(), bool overGlass = false) const;

private:
    struct Stamp {
        Date date{};
        int hour{}, minute{}, second{};
        bool operator==(const Stamp&) const = default;
    };
    Stamp stamp() const;
    bool calendar() const { return role == Role::Calendar || role == Role::Popup; }
    bool seconds() const { return !calendar() && prefs.seconds; }
    Response activate(Hit item);
    Response stepMonth(int delta);
    TimeFeed& feed;
    const Role role;
    Preferences prefs{};
    Part active{};
    std::optional<Date> choice; // empty follows today across midnight
    Stamp last{};
    bool visible{}, dirty{};
};

} // namespace vitra::e15::g
