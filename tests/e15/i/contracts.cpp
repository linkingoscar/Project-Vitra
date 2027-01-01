#include "e15/contracts.h"

#include <array>
#include <cstdio>
#include <stdexcept>

namespace {
using namespace vitra::e15;

void require(bool value, const char* message)
{
    if (!value) throw std::runtime_error(message);
}

constexpr Context current{(1ull << 40) | 1, 23, 0, 41};
constexpr Placement clockItem{(1ull << 48) | 1, current.screen, Surface::Clock, 0, 4.5f, 80, 40};
constexpr Placement month{1, 1, Surface::Calendar, 0, 0, 210, 240, true, false, Style::Solid};
constexpr std::array committed{clockItem, month};

void layouts()
{
    require(validLayout({}) && validLayout(committed), "empty or multi-screen layout rejected");
    require(!validLayout(committed, contractVersion + 1), "unknown layout contract");
    require(fits(clockItem, 80, 44.5) && !fits(clockItem, 80, 44) && !fits(clockItem, 79, 60),
            "workspace-relative DIP bounds");
    auto draft = committed;
    const auto invalid = [&](Placement p) {
        draft[1] = p;
        require(!validLayout(draft), "bad hidden placement accepted");
    };
    auto changed = [](auto field, auto value) {
        auto item = month;
        item.*field = value;
        return item;
    };
    invalid(changed(&Placement::id, clockItem.id));
    invalid(changed(&Placement::id, 0ull));
    invalid(changed(&Placement::screen, 0ull));
    invalid(changed(&Placement::kind, Surface{}));
    invalid(changed(&Placement::kind, Surface(255)));
    invalid(changed(&Placement::style, Style(255)));
    invalid(changed(&Placement::x, -1.f));
    invalid(changed(&Placement::width, 0.f));
    invalid(changed(&Placement::height, -1.f));
    invalid(changed(&Placement::y, std::numeric_limits<float>::quiet_NaN()));
    invalid(changed(&Placement::height, std::numeric_limits<float>::infinity()));
    invalid(changed(&Placement::width, (std::numeric_limits<float>::max)()));

    std::array<Placement, maxPlacements + 1> items{};
    std::uint64_t id{};
    for (auto& item : items) {
        item = clockItem;
        item.id = ++id;
    }
    const auto full = std::span(items).first(maxPlacements);
    require(validLayout(full) && !validLayout(items), "64-item limit");
    require(checkCommand({Action::AddClock, current, 5}, current, 5, full, true) == Result::Blocked &&
            checkCommand({Action::Remove, current, 6, 64}, current, 6, full, true) == Result::Accepted,
            "full layout must allow removing an instance but not adding one");
}

void commands()
{
    constexpr Command edit{Action::Update, current, 9, clockItem.id};
    const auto check = [](Command cmd, Context now = current) {
        return checkCommand(cmd, now, 9, committed, true);
    };
    require(check(edit) == Result::Accepted && matchesReply(edit, edit, current), "initial revision");
    require(check({Action::Remove, current, 9, 99}) == Result::Stale &&
            check({Action::Remove, current, 9, month.id}) == Result::Stale, "missing or foreign target");
    require(check({Action::Remove, current, 9}) == Result::Invalid &&
            check({Action::Update, current, 9}) == Result::Invalid &&
            check({Action(255), current, 9}) == Result::Invalid &&
            check({Action::Apply, current, 0}) == Result::Invalid, "malformed command");
    for (auto action : {Action::OpenControlCenter, Action::OpenComponentCenter, Action::OpenEditor,
                        Action::OpenSettings, Action::OpenCalendar, Action::AddTopBar, Action::AddClock,
                        Action::AddCalendar, Action::Apply, Action::Cancel, Action::Undo, Action::Reset,
                        Action::SelectFusion, Action::SelectImmersive, Action::RevealTaskbar}) {
        require(check({action, current, 9}) == Result::Accepted &&
                check({action, current, 9, clockItem.id}) == Result::Invalid, "target-free intent");
    }
    require(checkCommand(edit, current, 9, committed, false) == Result::Blocked, "permission revoked");
    require(checkCommand(edit, current, 0, committed, true) == Result::Stale &&
            checkCommand(edit, current, 10, committed, true) == Result::Stale, "consumed or superseded");
    for (auto field : {&Context::screen, &Context::topology, &Context::epoch, &Context::revision}) {
        auto now = current;
        ++(now.*field);
        const auto expected = field == &Context::revision ? Result::Conflict : Result::Stale;
        require(check(edit, now) == expected && !matchesReply(edit, edit, now), "context changed");
    }
    require(!matchesReply({}, edit, current) &&
            !matchesReply(edit, {Action::Update, current, 8, clockItem.id}, current) &&
            !matchesReply(edit, {Action::Remove, current, 9, clockItem.id}, current) &&
            !matchesReply(edit, {Action::Update, current, 9, month.id}, current), "unrelated reply");
    auto unresolved = current;
    unresolved.screen = 0;
    require(check({Action::Apply, unresolved, 9}, unresolved) == Result::Blocked &&
            check({Action::OpenControlCenter, unresolved, 9}, unresolved) == Result::Accepted,
            "unbound recovery UI or write policy");
    require(check({Action::SelectImmersive, unresolved, 9}, unresolved) == Result::Blocked &&
            checkCommand({Action::SelectFusion, current, 9}, current, 9, committed, false) == Result::Blocked,
            "taskbar changes require a bound screen and current permission");
    for (auto action : {Action::EnterPresentation, Action::StopCapture, Action::Exit, Action::RestoreWindows}) {
        const Command stop{action, current, 11};
        require(checkCommand(stop, {}, 0, {}, false) == Result::Accepted &&
                !matchesReply(stop, stop, current), "safety intent gated or counted as ordinary reply");
        require(check({action, current, 0}) == Result::Invalid &&
                check({action, current, 9, month.id}) == Result::Invalid, "malformed safety intent");
    }
}

void samples()
{
    const FrameSample copy{0, 0, Layer::Glass, Reason::Initial | Reason::Damage, 4096, false};
    FrameSample next{2, 6250, Layer::Glass, Reason::Retry, 0, true};
    require(follows(copy, next) && !copy.submitted && !follows(next, copy), "gap, copy or ordering");
    next.layer = Layer::Icons;
    require(validSample(next) && !follows(copy, next), "interleaved layer");
    next.layer = Layer::Glass;
    next.frame = 0;
    require(!follows(copy, next), "duplicate frame");
    next.frame = 1;
    next.timeUs = 0;
    require(!follows(copy, next), "duplicate timestamp");
    next.timeUs = (std::numeric_limits<std::uint64_t>::max)();
    require(!follows(next, {2, 1, Layer::Glass, Reason::Refresh}), "clock wrap");
    require(!validSample({}) && !validSample({1, 2, Layer(255)}) &&
            !validSample({1, 2, Layer::Icons, Reason(1u << 31)}), "unknown layer or reason");
}
} // namespace

int main()
{
    try {
        layouts();
        commands();
        samples();
        std::puts("E15 contracts: bounded layout, request identity, protection priority and layered samples passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "E15 contracts: %s\n", error.what());
        return 1;
    }
}
