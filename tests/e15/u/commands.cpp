#include "fixture.h"

int main()
{
    Fixture f;
    const auto b = f.bar, p = f.panel;
    REQUIRE(f.ui.focusBar());
    REQUIRE(GetFocus() == find(b, Item::Menu));
    press(GetFocus(), VK_RIGHT);
    REQUIRE(GetFocus() == find(b, Item::Calendar, L"09:41"));
    REQUIRE(f.ui.timeButton() == GetFocus());
    press(GetFocus(), VK_RETURN, true);
    REQUIRE(f.sent.empty());
    press(GetFocus(), VK_RETURN);
    REQUIRE(!f.last(Action::OpenCalendar).target);
    press(GetFocus(), VK_END);
    press(GetFocus(), VK_SPACE);
    f.last(Action::OpenControlCenter);
    REQUIRE(IsWindowVisible(p) && IsChild(p, GetFocus()));
    press(GetFocus(), VK_HOME);
    REQUIRE(GetFocus() == find(p, Item::Widgets)); // no safe handoff yet
    press(GetFocus(), VK_RETURN);
    f.last(Action::OpenComponentCenter);
    REQUIRE(GetFocus() == find(p, Item::Screens));
    press(GetFocus(), VK_TAB);
    press(GetFocus(), VK_RETURN);
    REQUIRE(f.last(Action::AddClock).context == f.state.here.context);
    press(GetFocus(), VK_ESCAPE);
    REQUIRE(GetFocus() == find(p, Item::Widgets));
    press(GetFocus(), VK_ESCAPE);
    REQUIRE(GetFocus() == find(b, Item::Center) && !IsWindowVisible(p));
    press(GetFocus(), VK_ESCAPE);
    REQUIRE(GetFocus() == f.owner.hwnd);
    f.answer.reset();
    REQUIRE(f.ui.focusBar());
    press(GetFocus(), VK_RIGHT);
    press(GetFocus(), VK_RETURN);
    const auto lateCalendar = f.last(Action::OpenCalendar);
    press(GetFocus(), VK_ESCAPE);
    REQUIRE(!f.ui.reply(lateCalendar, Result::Accepted) && GetFocus() == f.owner.hwnd);
    f.answer = Result::Accepted;

    constexpr Id second = 1ull << 44, id = second + 2;
    f.state.others = {{{second, 11, 8, 55}, L"副屏", true}, {{0, 11}, L"隔离屏", false}};
    f.state.committed = {{1, 1, Surface::TopBar, 0, 0, 800, 40},
                         {id, second, Surface::Calendar, 20, 40, 200, 260},
                         {id + 1, second, Surface::Calendar, 320, 40, 200, 260}};
    f.state.dockHandoff = true;
    f.ui.update(f.state);
    click(b, Item::Menu);
    click(p, Item::Center);
    const auto before = f.sent.size();
    auto toggle = find(p, Item::ToggleBar);
    SendMessageW(toggle, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(12, 12));
    ++f.state.here.context.revision;
    f.ui.update(f.state);
    SendMessageW(toggle, WM_LBUTTONUP, 0, MAKELPARAM(12, 12));
    REQUIRE(f.sent.size() == before);
    click(p, Item::ToggleBar);
    REQUIRE(f.last(Action::Update).target == 1 && f.sent.back().visible == false);
    REQUIRE(IsWindowVisible(b)); // no optimistic write
    f.state.committed[0].visible = false;
    f.ui.update(f.state);
    REQUIRE(!IsWindowVisible(b) && IsWindowVisible(p));
    REQUIRE(!f.ui.timeButton());
    f.ui.dismiss();
    REQUIRE(f.ui.openCenter());
    click(p, Item::ToggleBar);
    REQUIRE(f.sent.back().visible == true);
    click(p, Item::Widgets);
    click(p, Item::Screens);
    REQUIRE(!IsWindowEnabled(find(p, Item::Screen, L"隔离屏")));
    click(p, Item::Screen, L"副屏");
    click(p, Item::Month);
    REQUIRE(f.last(Action::AddCalendar).context == f.state.others[0].context);
    click(p, Item::Toggle, std::to_wstring(id).c_str());
    REQUIRE(f.last(Action::Update).target == id && !*f.sent.back().visible);
    click(p, Item::Remove, std::to_wstring(id + 1).c_str());
    REQUIRE(f.last(Action::Remove).target == id + 1);
    click(p, Item::Editor);
    REQUIRE(f.last(Action::OpenEditor).context.screen == second && !IsWindowVisible(p));
    REQUIRE(f.ui.openCenter());
    click(p, Item::Settings);
    f.last(Action::OpenSettings);

    REQUIRE(f.ui.openCenter());
    f.answer.reset();
    click(p, Item::Widgets);
    auto delayed = f.last(Action::OpenComponentCenter);
    REQUIRE(f.ui.current(delayed));
    const auto n = f.sent.size();
    click(p, Item::Widgets);
    REQUIRE(f.sent.size() == n);
    click(p, Item::Stop);
    REQUIRE(!f.ui.current(delayed));
    f.last(Action::StopCapture);
    REQUIRE(find(p, Item::Status, L"等待确认") && !f.ui.reply(delayed, Result::Accepted));
    click(p, Item::Widgets);
    auto next = f.last(Action::OpenComponentCenter);
    ++f.state.here.context.revision;
    f.ui.update(f.state);
    REQUIRE(!f.ui.reply(next, Result::Accepted));
    click(p, Item::Widgets);
    next = f.last(Action::OpenComponentCenter);
    REQUIRE(f.ui.reply(next, Result::Accepted) && !f.ui.reply(next, Result::Accepted));
    click(p, Item::Clock);
    const auto clock = f.last(Action::AddClock);
    press(GetFocus(), VK_F4);
    f.last(Action::EnterPresentation);
    REQUIRE(!IsWindowVisible(p) && !f.ui.reply(clock, Result::Accepted));
    f.answer = Result::Accepted;
    REQUIRE(f.ui.openCenter());
    f.answer = Result::Conflict;
    click(p, Item::Editor);
    REQUIRE(find(p, Item::Status, L"重新载入") && IsWindowVisible(p));
    f.state.suspended = true;
    f.ui.update(f.state);
    REQUIRE(!f.ui.openCenter() && !IsWindowVisible(p));
}
