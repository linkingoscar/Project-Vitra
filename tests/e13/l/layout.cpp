// Private catalog only. The fixture accepts opaque preference writes in
// memory. It never enumerates, starts, removes or changes an installed app.
#include "launcher.h"
#include "launcher/layout.h"
#include "vitra_preferences.h"

#include <cstdio>
#include <stdexcept>

namespace {
using vitra::dock::AppEntry;
using namespace vitra::dock::launcher;
using Patch = std::vector<Placement>;

void check(bool ok, const char* why)
{
    if (!ok) throw std::runtime_error(why);
}

int historyWrites{};
int32_t __cdecl record(uint32_t kind, const uint8_t*, uint32_t, const uint8_t*, uint32_t)
{
    if (kind != VG_LAUNCHER) return 0;
    ++historyWrites;
    return 1;
}

void verify(const Layout& layout, const std::vector<AppEntry>& apps)
{
    std::set<std::wstring> expected, found;
    for (const auto& app : apps) expected.insert(app.source);
    size_t total = 0;
    for (const auto& tile : layout.tiles()) {
        if (!tile.folder) {
            check(!tile.name.empty() && tile.appIds.empty(), "unresolved single");
            found.insert(tile.id);
            ++total;
        } else {
            check(tile.appIds.size() >= 2, "singleton folder");
            total += tile.appIds.size();
            found.insert(tile.appIds.begin(), tile.appIds.end());
        }
    }
    check(total == expected.size() && found == expected, "lost or duplicated an app");
}

void boundaries()
{
    using namespace atrium;
    Layout layout([](auto) { return true; });
    check(layout.refresh({}) && !layout.move(0, 1) && !layout.undo(), "empty layout");
    std::vector<AppEntry> apps{{L"甲", L"a"}, {L"重复", L"A"}};
    check(layout.refresh(apps) && layout.tiles().size() == 1 && !layout.merge(0, 0, L"g", L"组"),
          "duplicate import or self merge");
    apps = {{L"甲", L"a"}, {L"乙", L"b"}, {L"丙", L"c"}, {L"丁", L"d"}};
    check(layout.refresh(apps) && !layout.move(0, 4) && !layout.move(1, 1) &&
          !layout.merge(0, 1, L"C", L"组") && !layout.merge(0, 1, L"g", L" "),
          "invalid slot, collision or empty name");
    check(layout.merge(0, 1, L"g", L"工作") && layout.tiles()[0].appIds ==
          std::vector<std::wstring>{L"b", L"a"}, "target then dragged");
    check(!layout.merge(0, 2, L"g2", L"游戏") && !layout.merge(1, 2, L"g", L"游戏") &&
          !layout.extract(0, 2, 0) && !layout.extract(0, 1, 4), "nested or invalid group operation");
    check(layout.merge(1, 0, {}, {}) && layout.rename(0, L"工具") &&
          !layout.rename(0, L"bad\nname") && layout.tiles()[0].appIds.back() == L"c", "append and rename");
    verify(layout, apps);
    check(layout.extract(0, 1, 2) && layout.tiles()[2].id == L"a" &&
          layout.tiles()[0].appIds.size() == 2, "move member out of three");
    check(layout.dissolve(0) && layout.tiles()[0].name == L"乙" && layout.tiles()[1].name == L"丙" &&
          layout.undo() && layout.tiles()[0].name == L"工具", "dissolve and undo");
    check(layout.refresh(apps) && !layout.canUndo() && layout.tiles()[0].folder, "refresh");
    apps.erase(apps.begin() + 1);
    apps[1].label = L"新丙";
    check(layout.refresh(apps) && layout.tiles()[0].name == L"新丙", "uninstall dissolves and relabels");
    apps.push_back({L"乙", L"b"});
    check(layout.refresh(apps) && layout.refresh(apps), "reinstall");
    verify(layout, apps);
    check(!layout.restore(Patch{{0, {L"g", L"坏", true, {L"a", L"A"}}}}) &&
          !layout.restore(Patch{{0, {L"a"}}, {0, {L"b"}}}) &&
          !layout.restore(Patch{{5, {L"a"}}}) &&
          !layout.restore(Patch{{0, {L"g", L"坏", true, {L"a", L"unknown"}}}}),
          "malformed patch was accepted");
    verify(layout, apps);
    check(PageCount(24, 24) == 1 && PageCount(25, 24) == 2 && PageSlice(24, 1, 24).end == 0,
          "full page");
    check(SettlePageDrag(1, 3, -.25f, 0) == 1 && SettlePageDrag(1, 3, .25f, 0) == 1 &&
          SettlePageDrag(1, 3, -.26f, 0) == 2 && SettlePageDrag(1, 3, -.8f, 1.f) == 0,
          "quarter threshold or velocity precedence");
    const auto hint = ComputeDragEdgeHint(true, true, 0, 2, 1, 225, 450);
    check(hint.showRight && !hint.showLeft && hint.activeEdge == 1 && hint.progress == .5f &&
          !ComputeDragEdgeHint(true, false, 0, 2, 1, 450, 450).showRight, "edge dwell");
}

void recovery()
{
    Patch disk;
    int writes = 0;
    Layout model([&](auto patch) {
        ++writes;
        disk.assign(patch.begin(), patch.end());
        return true;
    });
    std::vector<AppEntry> apps{{L"甲", L"a"}, {L"乙", L"b"}, {L"丙", L"c"}, {L"丁", L"d"}};
    check(model.refresh(apps) && model.merge(1, 0, L"group:1", L"手工"), "setup group");
    check(!model.refresh({}, false) && model.tiles().front().folder &&
          !model.move(0, 1) && !model.canUndo() && writes == 1, "partial snapshot enabled changes");
    const auto oneGone = std::span(apps).subspan(1);
    check(model.refresh(oneGone) && !model.tiles().front().folder &&
          model.tiles().front().id == L"b" && model.move(2, 1), "edit while one member missing");
    check(disk.front().tile.folder && disk.front().tile.appIds.size() == 2, "lost hidden member");
    Layout restart([](auto) { return true; });
    check(restart.refresh(oneGone) && !restart.restore(disk) && restart.restore(disk, true),
          "missing IDs need an explicitly complete catalog");
    check(!restart.restore(Patch{{0, {L"g", L"坏", true, {L"x", L"X"}}}}, true),
          "duplicate missing IDs accepted");
    check(model.refresh(std::span(apps).subspan(2)) && model.tiles().size() == 2 &&
          model.move(1, 0) && writes == 3 && disk.front().tile.folder, "entire group missing");
    apps[0] = {L"甲新版", L"A"};
    apps.push_back({L"重复甲", L"a"});
    for (auto view : {&model, &restart}) {
        check(view->refresh(apps) && view->refresh(apps) && view->tiles().size() == 3 &&
              view->tiles()[0].name == L"手工" && view->entries(0).size() == 2 &&
              view->entries(0)[0].label == L"甲新版" && view->entries(0)[0].source == L"A" &&
              view->entries(0)[1].source == L"b", "reimport changed group order or used stale ID");
    }
    check(writes == 3, "refresh wrote to disk");
}

void categories()
{
    std::vector<AppEntry> apps{{L"甲", L"a"}, {L"乙", L"b"}, {L"丙", L"c"},
                               {L"丁", L"d"}, {L"戊", L"e"}, {L"未知", L"x"}};
    const Classifier fixture = [](const AppEntry& a) -> std::wstring_view {
        return a.source == L"x" ? L"" : L"开发";
    };
    bool locked = false;
    int writes = 0;
    Patch disk;
    Layout model([&](auto patch) {
        if (locked) return false;
        ++writes;
        disk.assign(patch.begin(), patch.end());
        return true;
    });
    check(model.refresh(apps) && model.merge(1, 0, L"group:1", L"手工") &&
          model.move(1, 2) && model.refresh(apps) && model.restore(disk), "manual priority fixture");
    check(!model.preview(0, fixture) && !model.preview(1, nullptr) && model.preview(1, fixture) &&
          model.tiles()[0].name == L"手工" && model.tiles()[1].name == L"开发" &&
          model.tiles()[1].appIds == std::vector<std::wstring>{L"d", L"e"} &&
          model.tiles()[2].id == L"c" && model.tiles()[3].id == L"x" && writes == 2,
          "preview touched a manual position, group, unknown app or disk");
    check(!model.applyPreview(2) && model.preview(2, fixture) && model.refresh(apps) &&
          !model.applyPreview(2) && writes == 2, "stale preview applied");
    locked = true;
    check(model.preview(3, fixture) && !model.applyPreview(3) && !model.canUndo() &&
          model.tiles().size() == 5 && writes == 2, "failed save published preview");
    locked = false;
    check(model.preview(3, fixture) && model.applyPreview(3) && !model.applyPreview(3) &&
          !model.preview(3, fixture) && writes == 3 && model.undo() && !model.canUndo() &&
          model.tiles().size() == 5 && writes == 4 && historyWrites == 2, "one change, one undo, no history");
    verify(model, apps);
#if __has_include("atrium/launchpad_category_rules.h")
    check(category({L"未知", L"C:\\Apps\\CODE.EXE"}) == L"开发" &&
          category({L"未知", L"shell:AppsFolder\\Microsoft.WindowsCalculator_8we!App"}) == L"系统工具" &&
          category({L"未知", L"shell:AppsFolder\\NotMicrosoft.WindowsCalculatorX!App"}).empty() &&
          category({L"微信开发者工具", L"test.lnk"}) == L"开发" &&
          category({L"未知", L"Code.lnk"}).empty(), "Atrium stem, package boundaries and Chinese samples");
    std::puts("L4: Atrium table adapter passed");
#endif
}

void largeCatalog()
{
    std::vector<AppEntry> apps;
    for (int i = 0; i < 2048; ++i)
        apps.push_back({L"应用" + std::to_wstring(i), L"app:" + std::to_wstring(i)});
    Patch saved;
    bool reject = false;
    Layout layout([&](std::span<const Placement> patch) {
        if (reject) return false;
        saved.assign(patch.begin(), patch.end());
        return true;
    });
    check(layout.refresh(apps), "large import");
    const auto tail = atrium::PageSlice(apps.size(), 85, 24);
    check(tail.begin == 2040 && tail.end == 2048 && layout.move(tail.end - 1, 0) &&
          layout.tiles()[0].id == apps.back().source && saved.size() == 1 &&
          saved[0].tile.name.empty(), "cross-page move was not sparse");
    check(layout.undo() && saved.empty(), "undo to default order");
    Library history;
    history.tracking = true;
    check(history.remember(apps.front().source) && history.save(L"fixture"), "history fixture");
    check(layout.merge(2047, 0, L"group", L"工作") && saved.size() == 1, "cross-page merge");
    verify(layout, apps);
    history.recent.clear();
    history.tracking = false;
    check(history.save(L"fixture") && historyWrites == 2, "clear and disable");
    reject = true;
    check(!layout.extract(0, 0, 2047) && layout.tiles().front().folder && layout.canUndo(),
          "failed save published a draft");
    Layout restart([](auto) { return true; });
    check(restart.refresh(apps) && restart.restore(saved) && restart.tiles().front().folder,
          "restart lost last committed group");
    verify(restart, apps);
    reject = false;
    check(layout.extract(0, 0, 2047) && layout.tiles().front().name == apps.back().label &&
          layout.tiles().back().name == apps.front().label, "singleton label or cross-page extraction");
    verify(layout, apps);
    check(restart.restore(saved) && restart.tiles().back().id == apps.front().source &&
          restart.tiles().front().id == apps.back().source, "sparse restore");
    reject = true;
    check(!layout.undo() && layout.tiles().size() == 2048, "failed undo published a draft");
    reject = false;
    check(layout.undo() && layout.tiles()[0].folder && layout.undo() && !layout.canUndo() &&
          saved.empty() && layout.tiles()[0].id == apps.front().source, "undo stack or retry");
    verify(layout, apps);
    check(!history.tracking && history.recent.empty() && historyWrites == 2, "layout replayed history");
}
}

int main()
{
    vg_register_preferences(record);
    try {
        boundaries();
        largeCatalog();
        recovery();
        categories();
        std::puts("L4: complete/partial snapshots, restart, hidden members, manual priority and one-shot preview passed");
        std::puts("L2: 2048 sources, sparse restore, failed writes, undo and history isolation passed");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "L2: %s\n", e.what());
        return 1;
    }
    vg_register_preferences(nullptr);
}
