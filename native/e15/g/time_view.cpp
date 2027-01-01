#include "time_view.h"
#include "modules/zen_metrics.h"
#include <cwchar>

namespace vitra::e15::g {
using namespace std::chrono;
namespace {
bool valid(Date d)
{
    return d.ok() && int(d.year()) >= 1 && int(d.year()) <= 9999;
}

Date dateOf(const SYSTEMTIME& t)
{
    if (t.wYear > 9999 || t.wMonth > 12 || t.wDay > 31 || t.wHour >= 24 ||
        t.wMinute >= 60 || t.wSecond >= 60 || t.wMilliseconds >= 1000) return {};
    const Date d = year{t.wYear}/t.wMonth/t.wDay;
    return valid(d) ? d : Date{};
}

std::wstring dateText(Date d)
{
    if (!valid(d)) return L"日期不可用";
    wchar_t text[32]{};
    swprintf_s(text, L"%04d-%02u-%02u", int(d.year()), unsigned(d.month()), unsigned(d.day()));
    return text;
}
} // namespace

Reading TimeHost::read() const
{
    Reading now;
    GetSystemTime(&now.utc);
    if (!SystemTimeToTzSpecificLocalTimeEx(nullptr, &now.utc, &now.local)) now.local = {};
    return now;
}

void TimeFeed::demand(int users, int seconds)
{
    const bool wasFast = fast != 0, wasActive = count != 0;
    count = unsigned(int(count) + users);
    fast = unsigned(int(fast) + seconds);
    if (wasActive == (count != 0) && wasFast == (fast != 0)) return;
    if (count) refresh();
    else {
        current = {};
        host.replaceWake({});
    }
}

void TimeFeed::refresh()
{
    if (!count) return;
    current = host.read();
    const auto& t = valid(dateOf(current.local)) ? current.local : current.utc;
    // Same boundary and early-wake allowance as clock_sample::Clock::refresh.
    const auto delay = zen::nextRefreshMs(t.wSecond, t.wMilliseconds, true, fast != 0, false);
    if (!++generation) ++generation;
    host.replaceWake({generation, delay.value_or(1000)});
}

bool TimeFeed::tick(UINT_PTR token)
{
    if (!count || !token || token != generation) return false;
    refresh();
    return true;
}

TimeView::TimeView(TimeFeed& source, Role kind)
    : feed(source), role(kind), active(calendar() ? Part::Day : kind == Role::Clock ? Part::Hours : Part::Open)
{}

void TimeView::show(bool on)
{
    if (on == visible) return;
    visible = dirty = on;
    const int delta = on ? 1 : -1;
    feed.demand(delta, seconds() ? delta : 0);
}

bool TimeView::configure(Preferences next)
{
    if (next.firstWeekday > 6 || next.utcMinutes.value_or(0) < -12 * 60 ||
        next.utcMinutes.value_or(0) > 14 * 60) return false;
    if (next != prefs) {
        const bool before = seconds();
        prefs = next;
        if (visible && before != seconds()) feed.demand(0, seconds() ? 1 : -1);
        dirty = true;
    }
    return true;
}

TimeView::Stamp TimeView::stamp() const
{
    if (!visible) return {};
    const auto& t = prefs.utcMinutes ? feed.current.utc : feed.current.local;
    auto d = dateOf(t);
    if (!valid(d)) return {};
    auto minute = int(t.wHour) * 60 + t.wMinute + prefs.utcMinutes.value_or(0);
    if (minute < 0 || minute >= 1440) {
        d = Date{sys_days{d} + days{minute < 0 ? -1 : 1}};
        if (!valid(d)) return {};
        minute = (minute + 1440) % 1440;
    }
    if (calendar()) return {d};
    return {d, minute / 60, minute % 60, seconds() ? t.wSecond : 0};
}

bool TimeView::takeChange()
{
    if (!visible) return false;
    const auto now = stamp();
    if (!dirty && now == last) return false;
    last = now;
    dirty = false;
    return true;
}

Date TimeView::today() const { return stamp().date; }
Date TimeView::selection() const { return choice.value_or(today()); }

// Lume C1 interaction model (six weeks, per-view selection). Gregorian
// arithmetic uses C++20 civil dates, with inactive padding beyond 1..9999.
std::array<Date, 42> TimeView::grid() const
{
    std::array<Date, 42> cells{};
    const auto selected = selection();
    if (!calendar() || !valid(selected)) return cells;
    const sys_days start{selected.year()/selected.month()/1};
    auto cursor = start - (weekday{start} - weekday{prefs.firstWeekday});
    for (auto& cell : cells) {
        if (valid(Date{cursor})) cell = Date{cursor};
        cursor += days{1};
    }
    return cells;
}

std::wstring TimeView::digits() const
{
    const auto now = stamp();
    if (!valid(now.date)) return L"--:--";
    const int h = prefs.twelveHour ? (now.hour + 11) % 12 + 1 : now.hour;
    wchar_t text[24]{};
    if (seconds()) swprintf_s(text, L"%02d:%02d:%02d", h, now.minute, now.second);
    else swprintf_s(text, L"%02d:%02d", h, now.minute);
    std::wstring result{text};
    if (prefs.twelveHour) result += now.hour < 12 ? L" AM" : L" PM";
    return result;
}

std::wstring TimeView::dateLabel() const
{
    const auto now = today();
    if (!valid(now)) return dateText(now);
    SYSTEMTIME local{};
    local.wYear = WORD(int(now.year()));
    local.wMonth = WORD(unsigned(now.month()));
    local.wDay = WORD(unsigned(now.day()));
    wchar_t date[64]{};
    if (GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &local, L"ddd  ·  yyyy-MM-dd", date, ARRAYSIZE(date), nullptr))
        return date;
    return dateText(now);
}

Hit TimeView::focus() const
{
    if (!visible) return {};
    return {active, active == Part::Day ? selection() : Date{}};
}

std::wstring TimeView::name(Hit item) const
{
    switch (item.part) {
    case Part::Open: return dateText(today()) + L"  " + digits() + L"，打开月历";
    case Part::Hours: return prefs.twelveHour ? L"切换至 24 小时制" : L"切换至 12 小时制";
    case Part::Seconds: return seconds() ? L"隐藏秒" : L"显示秒";
    case Part::Previous: return L"上个月";
    case Part::Next: return L"下个月";
    case Part::Day: return dateText(item.date) + (valid(item.date) && item.date == today() ? L"，今天" : L"");
    case Part::Today: return L"回到今天";
    case Part::Pin: return L"固定到桌面";
    case Part::Close: return calendar() ? L"关闭月历" : L"关闭时钟";
    default: return {};
    }
}

Response TimeView::select(Date date)
{
    if (!visible || !calendar()) return Response::Ignored;
    if (!valid(date)) return Response::InvalidDate;
    choice = date;
    active = Part::Day;
    dirty = true;
    return Response::Changed;
}

Response TimeView::stepMonth(int delta)
{
    const auto d = selection();
    if (!valid(d)) return Response::InvalidDate;
    const auto month = d.year()/d.month() + months{delta};
    return select(month/std::min(d.day(), (month/last_spec{}).day()));
}

Response TimeView::activate(Hit item)
{
    auto next = prefs;
    switch (item.part) {
    case Part::Open: return Response::OpenCalendar;
    case Part::Close: return Response::Close;
    case Part::Pin: return Response::PinCalendar;
    case Part::Hours: next.twelveHour = !prefs.twelveHour; break;
    case Part::Seconds: next.seconds = !prefs.seconds; break;
    case Part::Day: return select(item.date);
    case Part::Previous: return stepMonth(-1);
    case Part::Next: return stepMonth(1);
    case Part::Today:
        if (!valid(today())) return Response::InvalidDate;
        choice.reset();
        active = Part::Day;
        dirty = true;
        return Response::Changed;
    default: return Response::Ignored;
    }
    active = item.part;
    configure(next);
    return Response::Changed;
}

Response TimeView::click(const Face& face, POINT local)
{
    return activate(hit(face, local));
}

Response TimeView::key(WPARAM vk, bool shift)
{
    if (!visible) return Response::Ignored;
    if (vk == VK_ESCAPE) return Response::Close;
    if (vk == VK_SPACE || vk == VK_RETURN) return activate(focus());
    if (role == Role::TopBar) return Response::Ignored;
    if (vk == VK_TAB) {
        constexpr Part clockOrder[]{Part::Hours, Part::Seconds, Part::Close};
        constexpr Part calendarOrder[]{Part::Day, Part::Today, Part::Previous, Part::Next, Part::Close, Part::Pin};
        const std::span<const Part> order = calendar()
            ? std::span<const Part>{calendarOrder, role == Role::Popup ? 6u : 5u}
            : std::span<const Part>{clockOrder};
        const auto index = std::find(order.begin(), order.end(), active) - order.begin();
        active = order[(index + (shift ? order.size() - 1 : 1)) % order.size()];
        dirty = true;
        return Response::Changed;
    }
    if (!calendar()) return Response::Ignored;
    if (vk == VK_HOME) return activate({Part::Today});
    if (vk == VK_PRIOR || vk == VK_NEXT) return stepMonth(vk == VK_PRIOR ? -1 : 1);
    const int delta = vk == VK_LEFT ? -1 : vk == VK_RIGHT ? 1 : vk == VK_UP ? -7 : vk == VK_DOWN ? 7 : 0;
    if (!delta) return Response::Ignored;
    const auto d = selection();
    return valid(d) ? select(Date{sys_days{d} + days{delta}}) : Response::InvalidDate;
}
} // namespace vitra::e15::g
