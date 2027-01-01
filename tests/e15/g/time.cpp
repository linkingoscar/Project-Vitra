#include "fixture.h"

namespace {
using namespace fixture;
using namespace std::chrono;

void subscriptions()
{
    Host h;
    TimeFeed feed(h);
    feed.refresh();
    check(!h.reads && !feed.tick(0), "idle read");
    TimeView bar(feed, Role::TopBar), slow(feed, Role::Clock), fast(feed, Role::Clock), cal(feed, Role::Calendar);
    h.set(2024, 2, 28, 23, 59, 58, 900);
    bar.show(true);
    slow.show(true);
    fast.show(true);
    cal.show(true);
    check(feed.subscriptions() == 4 && h.reads == 1 && h.wake.delayMs == 1120, "shared minute");
    const auto old = h.wake;
    check(fast.configure({true, true}) && h.wake.delayMs == 120 && !feed.tick(old.token), "align seconds");
    check(fast.digits() == L"11:59:58 PM" && slow.digits() == bar.digits(), "clock options");
    check(fast.takeChange() && slow.takeChange() && cal.takeChange(), "first paint");
    h.set(2024, 2, 28, 23, 59, 59);
    const auto token = h.wake.token;
    check(feed.tick(token) && !feed.tick(token), "duplicate delivery");
    check(fast.takeChange() && !slow.takeChange() && !cal.takeChange(), "seconds redrew static siblings");
    const auto yesterday = bar.dateLabel();
    h.set(2024, 2, 29);
    check(feed.tick(h.wake.token) && fast.digits() == L"12:00:00 AM" && slow.digits() == L"00:00" &&
          cal.takeChange() && cal.selection() == 2024y/February/29, "midnight");
    check(bar.dateLabel() != yesterday && bar.dateLabel() == slow.dateLabel(), "bar/clock date mismatch");
    fast.show(false);
    check(h.wake.delayMs == 60020 && !fast.takeChange() && !fast.today().ok(), "release fast demand");
    slow.show(false);
    bar.show(false);
    check(feed.subscriptions() == 1 && h.wake.token && cal.today().ok(), "closed sibling");
    const auto stale = h.wake.token;
    cal.show(false);
    const auto reads = h.reads;
    feed.refresh();
    check(!feed.subscriptions() && !h.wake.token && !feed.tick(stale) && h.reads == reads, "wake after stop");
    h.set(2030, 1, 1, 12, 30);
    fast.show(true);
    check(!feed.tick(stale) && fast.digits() == L"12:30:00 PM", "resume or stale callback");
    h.set(2029, 12, 31, 22, 10, 5, 17);
    feed.refresh();
    check(fast.today() == 2029y/December/31 && h.wake.delayMs == 1003, "rollback");
    check(fast.configure({false, false, 1, 330}) && fast.today() == 2030y/January/1 &&
          fast.digits() == L"03:40", "fixed offset east");
    h.sample.local.wHour = 12;
    bar.show(true);
    feed.refresh();
    check(bar.digits() == L"12:10" && fast.digits() == L"03:40", "local zone change");
    h.set(2024, 3, 1, 0, 1);
    feed.refresh();
    check(fast.configure({false, false, 0, -60}) && fast.today() == 2024y/February/29, "fixed offset west");
    check(!fast.configure({false, false, 0, 841}) && fast.digits() == L"23:01", "invalid offset");
    h.set(2025, 2, 29);
    feed.refresh();
    check(bar.digits() == L"--:--" && !fast.today().ok(), "invalid input normalized");
}

void calendar()
{
    Host h;
    TimeFeed feed(h);
    h.set(2023, 12, 31);
    TimeView popup(feed, Role::Popup), desk(feed, Role::Calendar);
    popup.show(true);
    desk.show(true);
    check(popup.key(VK_NEXT) == Response::Changed && popup.selection() == 2024y/January/31 &&
          desk.selection() == 2023y/December/31, "independent New Year");
    popup.key(VK_NEXT);
    check(popup.selection() == 2024y/February/29 && popup.grid().front() == 2024y/January/29 &&
          popup.grid().back() == 2024y/March/10, "clamped February");
    check(popup.configure({false, false, 0}) && popup.grid()[0] == 2024y/January/28 &&
          !popup.configure({false, false, 7}), "week origin");
    popup.key(VK_RIGHT);
    popup.key(VK_DOWN);
    check(popup.selection() == 2024y/March/8, "forward by day/week");
    popup.key(VK_UP);
    popup.key(VK_LEFT);
    check(popup.selection() == 2024y/February/29, "back by day/week");
    h.set(2024, 1, 1);
    feed.refresh();
    check(popup.selection() == 2024y/February/29 && desk.selection() == 2024y/January/1, "browsing lost");
    check(popup.key(VK_HOME) == Response::Changed && popup.selection() == desk.today(), "today");
    check(desk.select(1900y/February/29) == Response::InvalidDate && desk.selection() == 2024y/January/1 &&
          desk.select(2000y/February/29) == Response::Changed, "Gregorian centuries");
    desk.select(1y/January/1);
    check(desk.key(VK_LEFT) == Response::InvalidDate && desk.key(VK_PRIOR) == Response::InvalidDate, "year 0");
    desk.select(9999y/December/31);
    check(desk.key(VK_RIGHT) == Response::InvalidDate && desk.key(VK_NEXT) == Response::InvalidDate &&
          !desk.grid().back().ok(), "year 10000");
    popup.show(false);
    check(popup.key(VK_HOME) == Response::Ignored && popup.select(2024y/May/1) == Response::Ignored,
          "late operation");
}
} // namespace

int main()
try {
    subscriptions();
    calendar();
    std::puts("G1 shared wake, midnight, leap years, independent month navigation and resume passed");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
