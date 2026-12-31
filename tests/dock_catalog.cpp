// Windows integration test, built with the Explorer launch route redirected to
// this binary. No external applications, titles or screenshots are exported.
#ifndef VITRA_DOCK_CATALOG_TEST
#error Dock catalog test requires the isolated launch fixture.
#endif

#include "catalog.h"

#include <objbase.h>
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <stdexcept>

namespace {
using namespace vitra::dock;

void require(bool pass, const char* message)
{
    if (!pass) throw std::runtime_error(message);
}

std::wstring name(DWORD parent, wchar_t suffix)
{
    return L"VitraCatalogFixture-" + std::to_wstring(parent) + suffix;
}

LRESULT CALLBACK fixtureProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == WM_TIMER) PostQuitMessage(2);
    if (msg == WM_APP) PostQuitMessage(0);
    if (msg == WM_APP + 1) {
        // The fixture can grant only its controller permission to switch windows.
        AllowSetForegroundWindow(static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWLP_USERDATA)));
        return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

int fixture(DWORD parent)
{
    WNDCLASSW wc{};
    wc.lpfnWndProc = fixtureProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.lpszClassName = L"VitraDockCatalogFixture";
    if (!RegisterClassW(&wc)) return 1;
    for (const wchar_t id : L"ABTH") {
        if (!id) break;
        HWND hwnd = CreateWindowExW(id == L'T' ? WS_EX_TOOLWINDOW : WS_EX_APPWINDOW,
            wc.lpszClassName, name(parent, id).c_str(), WS_OVERLAPPEDWINDOW,
            40, 40, 240, 120, nullptr, nullptr, wc.hInstance, nullptr);
        if (!hwnd) return 1;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, parent);
        if (id == L'A' && !SetTimer(hwnd, 1, 15000, nullptr)) return 1;
        if (id != L'H')
            ShowWindow(hwnd, id == L'B' ? SW_SHOWMINNOACTIVE : id == L'A' ? SW_SHOWNORMAL : SW_SHOWNOACTIVATE);
    }
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
    return int(msg.wParam);
}

template<class Predicate>
void waitFor(Predicate ready, const char* message)
{
    const auto until = GetTickCount64() + 4000;
    while (!ready()) {
        require(GetTickCount64() < until, message);
        Sleep(15);
    }
}

void run()
{
    Catalog catalog;
    require(!catalog.launch(0) && !catalog.launch(0xffff) && !catalog.activate(1),
            "unexpected action for an unknown ID");
    const DWORD parent = GetCurrentProcessId();
    const auto first = name(parent, L'A'), second = name(parent, L'B');
    require(catalog.launch(1), "fixture launch failed");
    HWND a{}, b{};
    waitFor([&] {
        a = FindWindowW(L"VitraDockCatalogFixture", first.c_str());
        b = FindWindowW(L"VitraDockCatalogFixture", second.c_str());
        return a && b && IsWindowVisible(a) && IsIconic(b) &&
               FindWindowW(L"VitraDockCatalogFixture", name(parent, L'H').c_str());
    }, "missing fixture windows");

    struct Cleanup {
        HWND window;
        ~Cleanup() { PostMessageW(window, WM_APP, 0, 0); }
    } cleanup{a};
    const auto find = [](const std::vector<Window>& windows, const std::wstring& title) {
        return std::find_if(windows.begin(), windows.end(), [&](const Window& w) { return w.title == title; });
    };
    const auto windows = catalog.scan();
    const auto left = find(windows, first), right = find(windows, second);
    require(left != windows.end() && right != windows.end(), "eligible windows missing");
    require(left->app >= 256 && left->app == right->app && left->token != right->token,
            "group identity or window tokens incorrect");
    require(find(windows, name(parent, L'T')) == windows.end() &&
            find(windows, name(parent, L'H')) == windows.end(), "tool or hidden window leaked");
    const auto again = catalog.scan();
    const auto previous = find(again, first);
    require(previous != again.end() && previous->token == left->token && previous->app == left->app,
            "scan invalidated a live target");
    HICON icon = catalog.icon(left->app, 48);
    require(icon != nullptr && DestroyIcon(icon), "missing owned icon");

    const auto switchTo = [&](HWND from, HWND target, std::uint64_t token) {
        SendMessageTimeoutW(from, WM_APP + 1, 0, 0, SMTO_ABORTIFHUNG, 500, nullptr);
        require(catalog.activate(token), "foreground activation rejected");
        waitFor([&] { return GetForegroundWindow() == target && !IsIconic(target); },
                "activation did not restore and foreground the selected window");
    };
    switchTo(a, b, right->token);
    switchTo(b, a, left->token);
    PostMessageW(b, WM_CLOSE, 0, 0);
    waitFor([&] { return !IsWindow(b); }, "fixture window did not close");
    require(!catalog.activate(right->token), "accepted destroyed target before refresh");
    const auto refreshed = catalog.scan();
    require(find(refreshed, second) == refreshed.end() && !catalog.activate(right->token),
            "retired target survived refresh");
    std::puts("Dock catalog: launched own fixture, grouped, restored, switched and retired tokens");
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    if (argc == 3 && std::wcscmp(argv[1], L"--fixture") == 0) {
        const DWORD parent = std::wcstoul(argv[2], nullptr, 10);
        if (!parent || parent == ASFW_ANY) return 1;
        return fixture(parent);
    }
    if (argc != 1 || FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    int result = 0;
    try {
        run();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Dock catalog: %s\n", e.what());
        result = 1;
    }
    CoUninitialize();
    return result;
}
