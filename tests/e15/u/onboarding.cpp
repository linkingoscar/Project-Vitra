#include "fixture.h"

int main()
{
    Fixture f;
    const auto p = f.panel;
    auto& s = f.state;
    s.others = {{{2, 11, 27, 8}, L"副屏", true}};
    s.committed = {{1, 1, Surface::TopBar, 0, 0, 600, 40},
                   {2, 1, Surface::Clock, 100, 40, 200, 100},
                   {3, 2, Surface::Clock, 30, 12, 200, 150, true},
                   {4, 2, Surface::Calendar, 360, 20, 200, 180, false, false, Style::Solid}};
    f.ui.update(s);
    const auto old = s.committed;
    click(f.bar, Item::Menu);
    click(p, Item::Welcome);
    REQUIRE(f.sent.empty() && find(p, Item::Note, L"Ctrl+Shift+M"));
    click(p, Item::Widgets);
    f.last(Action::OpenComponentCenter);
    click(p, Item::Reset);
    click(p, Item::Screen, L"副屏");
    REQUIRE(!find(p, Item::ResetItem, L"时钟 2"));
    REQUIRE(!IsWindowEnabled(find(p, Item::ResetItem, L"时钟 3")));
    f.defaults = s.committed[1]; // injected wrong screen and id
    click(p, Item::ResetItem, L"月历 4");
    REQUIRE(!find(p, Item::Confirm) && f.sent.size() == 1);
    f.defaults = Placement{4, 2, Surface::Calendar, 24, 24, 320, 280};
    click(p, Item::ResetItem, L"月历 4");
    REQUIRE(find(p, Item::Note, L"隐藏　·　纯色") && find(p, Item::Note, L"显示　·　跟随主题"));
    REQUIRE(find(p, Item::Note, L"320.0 × 280.0") && find(p, Item::Note, L"360.0, 20.0"));
    REQUIRE(GetFocus() == find(p, Item::Back));
    press(GetFocus(), VK_ESCAPE);
    REQUIRE(GetFocus() == find(p, Item::ResetItem, L"月历 4") && f.sent.size() == 1);
    click(p, Item::ResetItem, L"月历 4");
    ++s.others[0].context.revision;
    f.ui.update(s);
    REQUIRE(!find(p, Item::Confirm) && f.sent.size() == 1);
    click(p, Item::ResetItem, L"月历 4");
    f.answer = Result::Failed;
    click(p, Item::Confirm);
    REQUIRE(!find(p, Item::Confirm) && find(p, Item::Status, L"失败") && s.committed == old);
    f.answer = Result::Accepted;
    click(p, Item::ResetItem, L"月历 4");
    click(p, Item::Confirm);
    REQUIRE(f.last(Action::Reset).target == 0 && f.sent.back().reset == f.defaults);
    REQUIRE(f.sent.back().command.context == s.others[0].context && s.committed == old);
    REQUIRE(!find(p, Item::Undo));
    s.committed[3] = *f.defaults;
    ++s.others[0].context.revision;
    s.others[0].canUndoReset = true;
    f.ui.update(s);
    click(p, Item::Undo);
    REQUIRE(f.last(Action::Undo).context == s.others[0].context && !f.sent.back().reset);
    f.ui.dismiss();
    s.fresh = false;
    f.ui.update(s);
    click(f.bar, Item::Menu);
    REQUIRE(!find(p, Item::Welcome));
}
