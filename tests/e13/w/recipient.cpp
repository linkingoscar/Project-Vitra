// Exercise the handoff to the real Catalog with only the controlled owner
// from tests/dock_catalog.cpp. Neither activation attempt may reach a switch.
#include "window_effects.h"
#include "preview_snapshot.h"
#include "preview_recipient.h"

#include <objbase.h>
#include <cstdio>
#include <stdexcept>

namespace {
using namespace vitra::dock;

void require(bool ok, const char* reason)
{
    if (!ok) throw std::runtime_error(reason);
}

template<class Predicate>
void waitFor(Predicate ready, const char* reason)
{
    const auto until = GetTickCount64() + 4000;
    while (!ready()) {
        require(GetTickCount64() < until, reason);
        Sleep(15);
    }
}

struct Child {
    PROCESS_INFORMATION process{};

    ~Child()
    {
        if (!process.hProcess) return;
        if (WaitForSingleObject(process.hThread, 0) == WAIT_TIMEOUT)
            PostThreadMessageW(process.dwThreadId, WM_QUIT, 0, 0);
        WaitForSingleObject(process.hProcess, 2000);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }

    bool owns(HWND hwnd) const
    {
        DWORD pid{};
        return hwnd && GetWindowThreadProcessId(hwnd, &pid) == process.dwThreadId &&
               pid == process.dwProcessId && WaitForSingleObject(process.hProcess, 0) == WAIT_TIMEOUT;
    }

    DWORD_PTR send(HWND hwnd, UINT message) const
    {
        DWORD_PTR result{};
        require(owns(hwnd) && SendMessageTimeoutW(hwnd, message, 0, 0, SMTO_ABORTIFHUNG, 2000, &result),
                "controlled window did not respond");
        return result;
    }
};

void handoff(HWND input)
{
    Child child;
    const auto parent = std::to_wstring(GetCurrentProcessId());
    auto args = L"fixture --pin-fixture " + parent + L" P";
    STARTUPINFOW start{sizeof(start)};
    require(CreateProcessW(VITRA_CATALOG_FIXTURE, args.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                           nullptr, nullptr, &start, &child.process), "start catalog fixture");
    Catalog catalog;
    std::optional<IconSource> source;
    const auto title = L"VitraCatalogFixture-" + parent + L"P";
    waitFor([&] {
        const auto owner = FindWindowW(L"VitraDockCatalogFixture", title.c_str());
        if (!child.owns(owner)) return false;
        catalog.scan();
        source = catalog.resolve(owner);
        return source && source->pid == child.process.dwProcessId && previewRecipient(*source) == owner;
    }, "missing catalog owner");

    // WM_APP + 3 creates an enabled dialog and disables its owner. Each
    // replacement has the same process, title, bounds and catalog token.
    const auto replace = [&](HWND prior) {
        if (prior) child.send(prior, WM_CLOSE);
        require(child.send(source->hwnd, WM_APP + 3) != 0, "create modal");
        HWND next{};
        waitFor([&] {
            next = previewRecipient(*source);
            return child.owns(next) && next != prior && GetWindow(next, GW_OWNER) == source->hwnd;
        }, "replacement dialog not ready");
        return next;
    };

    WindowEffects effects;
    uint64_t session{};
    const auto confirm = [&](HWND expected) {
        const auto inventory = catalog.scan();
        const auto snapshot = previewSnapshot(++session, source->app, inventory, catalog.iconSources(source->app));
        require(snapshot.targets.size() == 1 && snapshot.accepts(session, source->token, source) &&
                effects.preview(input, snapshot, {120, 450, 160, 490}, 0, 1, true) && !effects.animating() &&
                effects.previewKey(VK_RETURN), "confirm modal on reduced preview");
        MSG msg{};
        HWND recipient{};
        require(PeekMessageW(&msg, input, WindowEffects::selected, WindowEffects::selected, PM_REMOVE) &&
                msg.wParam == source->token && msg.lParam == LPARAM(session) &&
                effects.consumeSelection(msg.wParam, msg.lParam, &recipient) && recipient == expected &&
                !effects.active() && !effects.livePreviews(), "wrong confirmed recipient");
        return recipient;
    };

    const auto first = confirm(replace(nullptr));
    const auto second = replace(first);
    bool checked{};
    require(!catalog.activate(source->token, [&](const IconSource&) {
        checked = true;
        return false;
    }, first) && !checked, "changed recipient reached approval");

    const auto confirmed = confirm(second);
    HWND third{};
    const bool switched = catalog.activate(source->token, [&](const IconSource& current) {
        require(current.hwnd == source->hwnd && child.owns(current.hwnd) &&
                previewRecipient(current) == confirmed, "unexpected owner during approval");
        third = replace(confirmed);
        return true;
    }, confirmed);
    require(!switched && third && previewRecipient(*source) == third && catalog.resolve(source->token),
            "approval redirected to another dialog or lost the owner");
    require(PostThreadMessageW(child.process.dwThreadId, WM_QUIT, 0, 0) &&
            WaitForSingleObject(child.process.hProcess, 3000) == WAIT_OBJECT_0, "fixture did not exit");
    std::puts("W5 Catalog refused same-owner modal replacements after consumption and during approval");
}
}

int main()
{
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    const auto input = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"Panel", WS_POPUP,
                                       80, 430, 270, 80, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    int result{};
    try {
        require(input != nullptr, "create test panel");
        ShowWindow(input, SW_SHOWNOACTIVATE);
        handoff(input);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "W5 recipient: %s\n", error.what());
        result = 1;
    }
    if (input) DestroyWindow(input);
    CoUninitialize();
    return result;
}
