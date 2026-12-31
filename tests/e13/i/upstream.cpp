// Characterize the unmodified MIT sources in third-party/modules.json.
// Genie reversal follows Atrium native/tests/genie_mesh.cpp (8fda9ca).
#include <array>
#include <cstdio>
#include <stdexcept>
#include "atrium/folder_stack_layout.h"
#include "atrium/launchpad_category_rules.h"
#include "atrium/launchpad_model.h"
#include "atrium/genie_mesh.h"

namespace {
void require(bool value, const char* why)
{
    if (!value) throw std::runtime_error(why);
}

void launcher()
{
    using namespace atrium;
    require(PageCount(0, 16) == 0 && PageCount(2048, 15) == 137, "invalid page count");
    const auto tail = PageSlice(2048, 136, 15);
    require(tail.begin == 2040 && tail.end == 2048 &&
            SelectionOnPage(2039, 2048, 136, 15) == -1, "last page bounds");
    require(SettlePageDrag(1, 3, -.25f, 0) == 1 &&
            SettlePageDrag(1, 3, .4f, -1) == 2 &&
            SettlePageDrag(2, 3, -.5f, 0) == 2, "page drag boundaries");
    std::vector<LaunchpadTile> list{{L"a"}, {L"b"}, {L"c"}};
    require(!ReorderTiles(list, 3, 0) && ReorderTiles(list, 2, 0), "unsafe reorder");
    require(MergeIntoFolder(list, 0, 1, L"g", L"工作") && list.size() == 2 &&
            list.front().folder && list.front().appIds == std::vector<std::wstring>{L"a", L"c"},
            "folder order");
    require(!RemoveFromFolder(list, 0, 2), "out of range removal");
    // The upstream helper mutates the folder only. A controller must return
    // the removed ID to the top level and re-resolve labels on dissolution.
    const auto moved = list.front().appIds.back();
    require(RemoveFromFolder(list, 0, 1) && !list.front().folder &&
            list.front().id == L"a" && list.front().appIds.empty(), "one item folder");
    list.push_back({moved});
    require(list.size() == 3 && list[1].id == L"b" && list[2].id == L"c", "lost launch target");
}

void categoryTables()
{
    using namespace atrium::launchpad_rules;
    const auto contains = [](std::span<const CategoryRuleList> tables,
                             std::wstring_view preset, std::wstring_view rule) {
        for (const auto& table : tables)
            if (table.preset == preset)
                for (const auto value : table.rules)
                    if (value == rule) return true;
        return false;
    };
    require(contains(kStemTables, L"dev", L"pwsh") &&
            contains(kAumidTables, L"system", L"microsoft.windowscalculator") &&
            contains(kPwaRuleTables, L"office", L"docs.google") &&
            contains(kFolderHintTables, L"dev", L"开发工具"), "missing launchpad category rules");
}

void stacks()
{
    using namespace atrium;
    const RECT work{-2560, -200, 0, 1240};
    const std::vector<float> widths(1000, 900.f);
    for (const float scale : {1.f, 1.25f, 2.f}) {
        for (const auto edge : {BarEdge::Top, BarEdge::Bottom, BarEdge::Left, BarEdge::Right}) {
            const auto bar = edge == BarEdge::Top ? RECT{-1700, -180, -860, -30} :
                             edge == BarEdge::Bottom ? RECT{-1700, 1070, -860, 1220} :
                             edge == BarEdge::Left ? RECT{-2540, 100, -2390, 940} :
                             RECT{-170, 100, -20, 940};
            const auto panel = FanPlacement(bar, bar, work, scale, edge, widths);
            RECT clipped{};
            require(IntersectRect(&clipped, &panel.window, &work) && EqualRect(&clipped, &panel.window),
                    "placement escaped negative-coordinate monitor");
            require(panel.fan != Vertical(edge) && panel.items.size() > 1 &&
                    panel.items.size() < widths.size(), "invalid stack page");
            const auto& icon = panel.items.front().icon;
            require(std::abs(icon.right - icon.left - (panel.fan ? kStackFanIcon : kStackColumnIcon)) < .01f,
                    "content scaled twice");
            const auto column = ColumnPlacement(bar, bar, work, scale, edge, 2);
            require(column.items.size() == 2 && !column.fan &&
                    ((column.items[0].icon.top > column.items[1].icon.top) == (edge == BarEdge::Bottom)),
                    "nearest row order");
        }
    }
}

void reversal()
{
    using namespace atrium;
    const auto window = reinterpret_cast<HWND>(UINT_PTR{123});
    for (const double at : {20., 200., 380.}) {
        GenieFlightStateMachine flight({.flightMs = 400.});
        int restored{};
        const auto id = flight.BeginMinimize(window, 0., nullptr, false);
        flight.Tick(at);
        require(flight.TurnsBack(window), "cannot reverse flight");
        require(flight.BeginRestore(window, at, [&] { ++restored; }) == id &&
                flight.BeginRestore(window, at, [&] { ++restored; }) == id, "duplicate flight");
        flight.Tick(at);
        const auto frames = flight.ActiveFrames();
        require(frames.size() == 1 && frames[0].isRestore &&
                std::abs(frames[0].meshT - at / 400.) < .001, "restore jumped");
        for (const auto& action : flight.Tick(at * 2 + 1)) action();
        require(restored == 1, "restore not delivered exactly once");
    }
}
}

int main()
{
    try {
        launcher();
        categoryTables();
        stacks();
        reversal();
        std::puts("E13 upstream: launchpad, category tables, four-edge stack placement and Genie reversal passed");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "E13 upstream: %s\n", e.what());
        return 1;
    }
}
