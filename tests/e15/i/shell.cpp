// Exercise only windows created by this process. No Shell lookup, UIA,
// taskbar messages, global input, desktop sampling or work-area changes.
#include "e15/i/shell_visibility.h"
#include <windows.h>
#include <cstdio>
#include <optional>
#include <stdexcept>
#include <thread>
#include <utility>

namespace {
using vitra::e15::ShellVisibility;

void require(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

struct OwnedBar {
    HWND bar = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"",
        WS_POPUP, 0, 0, 96, 24, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    HWND tray = bar ? CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE,
        64, 0, 32, 24, bar, nullptr, GetModuleHandleW(nullptr), nullptr) : nullptr;
    ~OwnedBar() { if (bar) DestroyWindow(bar); }
    void update(const ShellVisibility& gate, std::uint64_t generation)
    {
        ShowWindow(bar, gate.shouldHide(generation) ? SW_HIDE : SW_SHOWNOACTIVATE);
    }
    bool reachable() const { return IsWindowVisible(bar) && IsWindowVisible(tray); }
};

void exercise()
{
    OwnedBar fixture;
    require(fixture.bar && fixture.tray, "cannot create owned bar");
    std::optional<ShellVisibility::Reveal> late;
    {
        ShellVisibility first(12);
        fixture.update(first, 12);
        require(fixture.reachable() && !first.arm(0) && !first.arm(11) && !first.reveal(12),
                "preflight or generation failed");
        require(first.arm(12) && !first.shouldHide(11) && !first.reveal(11), "stale request");
        fixture.update(first, 12);
        require(!fixture.reachable(), "hidden parent must invalidate the visible tray path");
        {
            auto tray = first.reveal(12);
            require(tray && first.outstanding() == 1, "tray reveal");
            fixture.update(first, 12);
            require(fixture.reachable(), "tray unavailable during temporary reveal");
            auto popup = first.reveal(12);
            require(popup && first.outstanding() == 2, "nested popup");
            std::thread completion([held = std::move(tray)] { (void)held; });
            completion.join();
            require(first.outstanding() == 1 && !first.shouldHide(12), "premature hide");
        }
        require(first.shouldHide(12), "last popup did not release reveal");
        late.emplace(first.reveal(12));
        first.stop();
        require(!first.reveal(12) && !first.shouldHide(12) && !first.arm(12), "stop must win");
    }
    ShellVisibility next(13);
    require(next.arm(13), "new generation");
    {
        auto popup = next.reveal(13);
        late.reset();
        require(popup && next.outstanding() == 1 && !next.shouldHide(13), "old release affected new shell");
    }
    fixture.update(next, 13);
    require(!fixture.reachable(), "new generation lost hide decision");
    next.stop();
    fixture.update(next, 13);
    require(fixture.reachable(), "native fallback unavailable");
}
} // namespace

int main()
{
    try {
        for (int round = 0; round < 10; ++round) exercise();
        std::puts("E15 owned bar x10: tray visibility, nested reveals, stop and stale release passed");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "E15 owned bar: %s\n", error.what());
        return 1;
    }
}
