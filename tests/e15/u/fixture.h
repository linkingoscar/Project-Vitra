#pragma once

#include "e15/u/internal.h"
#include <cstdio>
#include <cstdlib>

namespace {
using namespace vitra::e15;
using namespace vitra::e15::u;

#define REQUIRE(expr) do { if (!(expr)) { \
    std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); std::exit(1); \
} } while (false)

struct Window {
    HWND hwnd{CreateWindowW(L"STATIC", L"Vitra U test owner", WS_POPUP | WS_VISIBLE,
        0, 0, 12, 12, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr)};
    ~Window() { DestroyWindow(hwnd); }
};

inline std::wstring caption(HWND child)
{
    wchar_t buffer[512]{};
    GetWindowTextW(child, buffer, ARRAYSIZE(buffer));
    return buffer;
}

inline HWND find(HWND parent, Item item, PCWSTR text = L"")
{
    for (auto h = GetWindow(parent, GW_CHILD); h; h = GetWindow(h, GW_HWNDNEXT))
        if (GetDlgCtrlID(h) == int(item) && caption(h).find(text) != std::wstring::npos) return h;
    return nullptr;
}

inline void press(HWND child, WPARAM key, bool repeat = false)
{
    REQUIRE(child && IsWindowVisible(child));
    SendMessageW(child, WM_KEYDOWN, key, repeat ? 1LL << 30 : 0);
}

inline void click(HWND parent, Item item, PCWSTR label = L"")
{
    auto child = find(parent, item, label);
    REQUIRE(child && IsWindowVisible(child) && IsWindowEnabled(child));
    SendMessageW(child, BM_CLICK, 0, 0);
}

struct Fixture {
    Window owner;
    std::vector<Intent> sent;
    std::vector<Command> released;
    std::vector<std::pair<Shortcut, Id>> shortcuts;
    std::optional<Placement> defaults;
    std::optional<Result> answer{Result::Accepted};
    Snapshot state;
    Experience ui;
    HWND bar{}, panel{};
    explicit Fixture(bool available = true)
    {
        REQUIRE(owner.hwnd);
        SetFocus(owner.hwnd);
        Routes routes;
        routes.shellAvailable = available;
        routes.dockMoveAvailable = true;
        routes.route = [&](Intent intent) {
            REQUIRE(validCommand(intent.command));
            for (const auto& previous : sent) REQUIRE(previous.command.request != intent.command.request);
            sent.push_back(intent);
            return answer;
        };
        routes.release = [&](Command cmd) { released.push_back(cmd); };
        routes.preview = [&](Context, Id) { return defaults; };
        routes.shortcut = [&](Shortcut s, Context ctx, Id endpoint) {
            REQUIRE(ctx == state.here.context);
            shortcuts.emplace_back(s, endpoint);
            return Result::Accepted;
        };
        REQUIRE(ui.create(owner.hwnd, routes));
        bar = ui.bar();
        panel = ui.panel();
        REQUIRE(!IsWindowVisible(bar) && !IsWindowVisible(panel));
        state.work = {20, 40, 1260, 880};
        state.here = {{1, 11, 0, 7}, L"主屏", true};
        state.fresh = true;
        state.time = L"09:41";
        state.date = L"6 月 18 日";
        state.system = {ShellMode::Immersive, ShellMode::Immersive, ShellIssue::None, true, 0};
        ui.update(state);
        REQUIRE(IsWindowVisible(bar) && GetFocus() == owner.hwnd);
    }
    const Command& last(Action action) const
    {
        REQUIRE(!sent.empty() && sent.back().command.action == action);
        return sent.back().command;
    }
};
} // namespace
