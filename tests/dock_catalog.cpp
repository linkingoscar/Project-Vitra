// Windows integration test, built with the Explorer launch route redirected to
// this binary. No external applications, titles or screenshots are exported.
#ifndef VITRA_DOCK_CATALOG_TEST
#error Dock catalog test requires the isolated launch fixture.
#endif

#include "catalog.h"
#include "identity.h"
#include "icons.h"
#include "dock_fixture_model.h"
#include "vitra_grouping.h"

#include <objbase.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <propsys.h>
#include <propkey.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <filesystem>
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

using dock_fixture::setModel;

LRESULT CALLBACK fixtureProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == WM_TIMER) PostQuitMessage(2);
    if (msg == WM_APP) PostQuitMessage(0);
    if (msg == WM_APP + 1) {
        // The fixture can grant only its controller permission to switch windows.
        AllowSetForegroundWindow(static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWLP_USERDATA)));
        return 0;
    }
    if (msg == WM_APP + 2) return setModel(hwnd, L"Vitra.Fixture.Second");
    if (msg == WM_APP + 4) return setModel(hwnd, L"Vitra.Fixture.First");
    if (msg == WM_APP + 3) {
        const auto popup = CreateWindowExW(0, L"VitraDockCatalogFixture", L"Vitra test dialog",
            WS_POPUP | WS_CAPTION, 60, 60, 200, 96, hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!popup) return 0;
        EnableWindow(hwnd, FALSE);
        ShowWindow(popup, SW_SHOWNORMAL);
        return TRUE;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

int fixture(DWORD parent, wchar_t variant = 0)
{
    struct WindowIds {
        HWND windows[2]{};
        ~WindowIds() {
            // Clear test-owned shell properties before the windows close.
            for (auto window : windows)
                if (window && IsWindow(window)) setModel(window, {});
        }
    } ids;
    // The fixture is launched from a console test binary. Keep the process's
    // visible windows limited to the controlled GUI windows below.
    FreeConsole();
    WNDCLASSW wc{};
    wc.lpfnWndProc = fixtureProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.lpszClassName = L"VitraDockCatalogFixture";
    if (!RegisterClassW(&wc)) return 1;
    constexpr auto frame = L"ApplicationFrameWindow";
    WNDCLASSW proxy = wc;
    proxy.lpszClassName = frame;
    if (!RegisterClassW(&proxy)) return 1;
    const wchar_t single[]{variant, 0};
    for (const wchar_t id : std::wstring_view(variant ? single : L"ABTCDFGH")) {
        if (!id) break;
        HWND hwnd = CreateWindowExW(id == L'T' ? WS_EX_TOOLWINDOW : WS_EX_APPWINDOW,
            id == L'F' || id == L'G' ? frame : wc.lpszClassName,
            name(parent, id).c_str(), WS_OVERLAPPEDWINDOW,
            40, 40, 240, 120, nullptr, nullptr, wc.hInstance, nullptr);
        if (!hwnd) return 1;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, parent);
        if (id == L'C' || id == L'D') {
            ids.windows[id - L'C'] = hwnd;
            if (!setModel(hwnd, id == L'C' ? L"Vitra.Fixture.First" : L"Vitra.Fixture.Second")) return 1;
        }
        if ((variant || id == L'A') && !SetTimer(hwnd, 1, 25000, nullptr)) return 1;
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

// Deliberately permissive for our own executable. Native identity and pin
// protections must hold even with a policy that asks for the wrong group.
uint32_t __cdecl groupingStub(VgGroupPath child, const VgGroupPath* pins, uint32_t count)
{
    const auto path = [](VgGroupPath p) {
        return std::wstring_view(reinterpret_cast<const wchar_t*>(p.data), p.length);
    };
    if (!count || !path(child).ends_with(L"\\vitra_dock_catalog.exe")) return 0;
    if (path(pins[0]).ends_with(L"\\InvalidLauncher.exe")) return count + 1;
    return path(pins[0]).ends_with(L"\\FixtureLauncher.exe") ? 1u : 0u;
}

void grouping(Catalog& catalog, const Window& running, const Launch& program)
{
    auto launcher = program;
    const auto dir = std::filesystem::path(program.target).parent_path();
    launcher.source = launcher.target = (dir / L"FixtureLauncher.exe").native();
    const auto lookup = [&] {
        const auto current = catalog.scan();
        const auto item = std::ranges::find(current, running.title, &Window::title);
        require(item != current.end(), "grouping lost the controlled window");
        for (const auto& w : current) {
            if (w.title == name(GetCurrentProcessId(), L'C') || w.title == name(GetCurrentProcessId(), L'D') ||
                w.title == name(GetCurrentProcessId(), L'F') || w.title == name(GetCurrentProcessId(), L'G'))
                require(w.app != 16, "grouping overrode an explicit app ID or hosted frame");
        }
        return *item;
    };
    vg_register_grouping(groupingStub);
    require(catalog.bind({{16, launcher}}), "missing fixture launcher binding");
    const auto grouped = lookup();
    const auto icons = catalog.iconSources(16);
    require(grouped.app == 16 && grouped.token != running.token && lookup().token == grouped.token &&
            icons.size() > 1 && icons.front().file == launcher.target && catalog.pinSource(16).empty(),
            "grouping changed the launch source, lost icons or invalidated a stable token");
    require(catalog.bind({{16, launcher}, {17, program}}) && !catalog.activate(grouped.token) && lookup().app == 17 &&
            !catalog.activate(grouped.token), "direct pin did not supersede the helper hint");
    auto profile = launcher;
    profile.args = L"--profile separate";
    require(catalog.bind({{16, launcher}, {17, profile}}) && lookup().app >= 256,
            "conflicting launch variants were merged");
    require(catalog.bind({{16, profile}}) && lookup().app >= 256, "argument pin absorbed a helper");
    profile = launcher;
    profile.model = L"Vitra.Explicit";
    require(catalog.bind({{16, profile}}) && lookup().app >= 256, "model pin absorbed a helper");
    launcher.source = launcher.target = (dir / L"InvalidLauncher.exe").native();
    require(catalog.bind({{16, launcher}}) && lookup().app >= 256, "out-of-range hint accepted");
    require(catalog.bind({}), "grouping fixture cleanup");
    std::puts("Dock grouping: identities, direct pins, ambiguous profiles and launch sources passed");
}

void pinning(Catalog& catalog, const Window& running)
{
    namespace fs = std::filesystem;
    const DWORD parent = GetCurrentProcessId();
    wchar_t module[1024]{};
    const auto n = GetModuleFileNameW(nullptr, module, ARRAYSIZE(module));
    const auto source = catalog.pinSource(running.app);
    const auto pin = resolveLaunch(source);
    require(n && n < ARRAYSIZE(module) && pin && fs::equivalent(source, module) &&
            !catalog.builtin(*pin) && pin->args.empty(), "wrong launch source for running process");
    grouping(catalog, running, *pin);
    require(catalog.bind({{16, *pin}}) && !catalog.bind({{16, *pin}}), "repeat bind changed a pin");
    const auto fixed = catalog.scan();
    const auto mapped = std::ranges::find(fixed, running.title, &Window::title);
    const auto fixedIcons = catalog.iconSources(16);
    require(mapped != fixed.end() && mapped->app == 16 && mapped->token != running.token &&
            !catalog.activate(running.token) && fixedIcons.size() > 1 &&
            fixedIcons.front().file == pin->target && !fixedIcons.front().hwnd,
            "running window did not move to a file-backed pin");
    for (const auto& w : fixed) {
        if (w.title == name(parent, L'C') || w.title == name(parent, L'D') ||
            w.title == name(parent, L'F') || w.title == name(parent, L'G'))
            require(w.app != 16, "plain program claimed a distinct explicit ID or anonymous hosted window");
    }
    require(catalog.bind({}), "unpin was ignored");
    const auto free = catalog.scan();
    const auto dynamic = std::ranges::find(free, running.title, &Window::title);
    require(dynamic != free.end() && dynamic->app >= 256 && !catalog.activate(mapped->token) &&
            catalog.iconSources(16).empty(), "unpin lost a running window or retained a stale target");

    // Two shortcuts use the very same executable. A path match alone cannot
    // assign existing windows to either profile. The launched PIDs can.
    struct Links {
        fs::path directory;
        ~Links()
        {
            DeleteFileW((directory / L"P.lnk").c_str());
            DeleteFileW((directory / L"Q.lnk").c_str());
            RemoveDirectoryW(directory.c_str());
        }
    };
    const auto dir = fs::temp_directory_path() / (name(parent, L'L') + std::to_wstring(GetTickCount64()));
    require(fs::create_directory(dir), "missing shortcut fixture directory");
    Links links{dir};
    const auto shortcut = [&](wchar_t letter) {
        const auto file = dir / (std::wstring(1, letter) + L".lnk");
        const auto args = L"--pin-fixture " + std::to_wstring(parent) + L" " + letter;
        Microsoft::WRL::ComPtr<IShellLinkW> link;
        Microsoft::WRL::ComPtr<IPersistFile> store;
        require(SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                           IID_PPV_ARGS(link.GetAddressOf()))) &&
                SUCCEEDED(link->SetPath(module)) && SUCCEEDED(link->SetArguments(args.c_str())) &&
                SUCCEEDED(link.As(&store)) && SUCCEEDED(store->Save(file.c_str(), TRUE)),
                "cannot create profile shortcut");
        const auto app = resolveLaunch(file.native());
        require(app && app->args == args, "missing shortcut arguments");
        return *app;
    };
    const auto p = shortcut(L'P'), q = shortcut(L'Q');
    require(catalog.bind({{16, p}}), "profile binding failed");
    catalog.scan();
    require(catalog.iconSources(16).size() == 1, "single argument variant claimed a plain process");
    require(!sameLaunch(p, q) && catalog.bind({{16, p}, {17, q}}), "argument variants merged");
    catalog.scan();
    const auto idle = catalog.iconSources(16);
    require(idle.size() == 1 && idle[0].file == p.target && !idle[0].hwnd &&
            idle[0].token != fixedIcons.front().token && catalog.iconSources(17).size() == 1,
            "ambiguous profile claimed an unrelated window or reused old icon data");

    struct Profile {
        HWND hwnd{};
        ~Profile() { if (hwnd) PostMessageW(hwnd, WM_APP, 0, 0); }
    } profiles[2];
    for (unsigned i = 0; i < 2; ++i) {
        const auto title = name(parent, wchar_t(L'P' + i));
        const auto id = 16u + i;
        bool checked = false;
        require(!catalog.launch(id, [&] { checked = true; return false; }) && checked,
                "cancelled launch bypassed final approval");
        require(catalog.launch(id), "profile launch failed");
        waitFor([&] {
            profiles[i].hwnd = FindWindowW(L"VitraDockCatalogFixture", title.c_str());
            const auto rows = catalog.scan();
            const auto row = std::ranges::find(rows, title, &Window::title);
            return profiles[i].hwnd && row != rows.end() && row->app == id;
        }, "shortcut did not claim its new process");
    }
    const auto a = catalog.iconSources(16), b = catalog.iconSources(17);
    require(a.size() == 2 && b.size() == 2 && a[1].hwnd == profiles[0].hwnd &&
            b[1].hwnd == profiles[1].hwnd && a[1].pid != b[1].pid, "profile windows crossed");
    Profile another;
    require(catalog.launch(16), "second launch of the same shortcut failed");
    waitFor([&] {
        catalog.scan();
        const auto group = catalog.iconSources(16);
        if (group.size() != 3 || group[1].token != a[1].token || group[2].pid == a[1].pid) return false;
        another.hwnd = group[2].hwnd;
        return true;
    }, "new process displaced the original instance");
    PostMessageW(another.hwnd, WM_APP, 0, 0);
    waitFor([&] { return !IsWindow(another.hwnd); }, "second instance failed to close");
    another.hwnd = nullptr;
    PostMessageW(profiles[0].hwnd, WM_APP, 0, 0);
    waitFor([&] { return !IsWindow(profiles[0].hwnd); }, "profile failed to close");
    profiles[0].hwnd = nullptr;
    catalog.scan();
    const auto closed = catalog.iconSources(16);
    require(closed.size() == 1 && closed[0].token == idle[0].token && closed[0].file == p.target &&
            catalog.pinSource(16).empty() && !catalog.activate(a[1].token) &&
            catalog.iconSources(17).size() == 2, "closed pin lost its icon or retained a stale window");
    std::puts("Dock pinning: running, unpinned, profile PID matching and stopped states passed");
}

void run()
{
    require(identity::same(identity::imagePath(L"\\\\?\\C:\\Tools\\Bin/../Demo.EXE"),
                           L"c:\\tools\\demo.exe") &&
            identity::same(identity::imagePath(L"\\\\?\\UNC\\host\\share\\demo.exe"),
                           L"\\\\host\\share\\demo.exe"), "path fallback not normalized");
    require(identity::sharedHost(L"C:\\Windows\\System32\\RUNDLL32.EXE") &&
            !identity::sharedHost(L"C:\\Clients\\myrundll32.exe"), "shared host matching failed");
    const auto group = [](const wchar_t* file, const wchar_t* package = L"") {
        return identity::groupKey(file, L"Vitra.Fixture.First", package);
    };
    require(!identity::same(group(L"C:\\A.exe"), group(L"C:\\B.exe")) &&
            !identity::same(group(L"C:\\A.exe", L"P!A"), group(L"C:\\A.exe", L"P!B")) &&
            identity::same(group(L"C:\\A.exe", L"P!A"), group(L"C:\\B.exe", L"P!A")),
            "untrusted window ID escaped the package or executable namespace");
    Catalog catalog;
    require(!catalog.launch(0) && !catalog.launch(0xffff) && !catalog.activate(1) &&
            catalog.iconSources(1).empty(),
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
    // FindWindow can succeed before DWM and the virtual desktop manager
    // publish all the new windows. Wait for two complete inventories before
    // checking token stability. Never log unrelated window titles or paths.
    std::vector<Window> windows, again;
    int consecutive = 0;
    const auto deadline = GetTickCount64() + 4000;
    while (consecutive < 2) {
        windows.swap(again);
        again = catalog.scan();
        bool ready = true;
        const bool expired = GetTickCount64() >= deadline;
        for (const wchar_t id : L"ABCDFG") {
            if (!id || find(again, name(parent, id)) != again.end()) continue;
            ready = false;
            if (expired) {
                const HWND hwnd = FindWindowW(nullptr, name(parent, id).c_str());
                DWORD cloak{};
                DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloak, sizeof(cloak));
                std::fprintf(stderr, "Fixture %c absent: exists=%d visible=%d minimized=%d cloak=%lu\n",
                             char(id), IsWindow(hwnd), IsWindowVisible(hwnd), IsIconic(hwnd), cloak);
            }
        }
        consecutive = ready ? consecutive + 1 : 0;
        require(!expired, "fixture did not settle");
        if (consecutive < 2) Sleep(20);
    }
    const auto left = find(windows, first), right = find(windows, second);
    require(left != windows.end() && right != windows.end(), "eligible windows missing");
    require(left->app >= 256 && left->app == right->app && left->token != right->token,
            "group identity or window tokens incorrect");
    require(find(windows, name(parent, L'T')) == windows.end() &&
            find(windows, name(parent, L'H')) == windows.end(), "tool or hidden window leaked");
    const auto repeatedA = find(again, first), repeatedB = find(again, second);
    require(repeatedA != again.end() && repeatedA->token == left->token && repeatedA->app == left->app &&
            repeatedB != again.end() && repeatedB->token == right->token && repeatedB->app == right->app,
            "scan invalidated a live target");
    DWORD child{};
    GetWindowThreadProcessId(a, &child);
    // Simulate cancellation during the final STA resolution. Even a valid
    // token must stay minimized until there is a new explicit switch.
    bool checked = false;
    require(!catalog.activate(right->token, [&](const IconSource& resolved) {
        checked = resolved.hwnd == b && resolved.pid == child && resolved.app == right->app &&
                  resolved.token == right->token;
        return false;
    }) && checked && IsIconic(b), "cancelled activation reached the minimized window");
    require(!catalog.activate(right->token, {}, a) && IsIconic(b),
            "mismatched preview receiver restored a window");
    const auto icons = catalog.iconSources(left->app);
    require(icons.size() == 2 && icons[0].token < icons[1].token, "missing or unordered icon sources");
    for (const auto& candidate : icons)
        require(candidate.app == left->app && candidate.pid == child &&
                ((candidate.hwnd == a && candidate.token == left->token) ||
                 (candidate.hwnd == b && candidate.token == right->token)), "incorrect cached icon source");
    const auto& icon = icons.front();
    auto image = loadIconPixels(icon, 48);
    require(!image.Empty() && image.ByteSize() == 48 * 48 * 4, "failed to decode fixture icon");
    bool opaque = false;
    for (size_t i = 3; i < image.ByteSize(); i += 4) opaque |= image.Bytes()[i] != 0;
    require(opaque, "fixture icon was fully transparent");
    const auto gdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    const auto user = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    for (int i = 0; i < 16; ++i)
        require(!loadIconPixels(icon, 48).Empty(), "repeated decode failed");
    require(GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS) <= gdi + 1 &&
            GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS) <= user + 1, "leaked icon or GDI handles");
    auto wrongOwner = icon;
    wrongOwner.pid = parent;
    require(loadIconPixels(wrongOwner, 48).Empty() && loadIconPixels(icon, 257).Empty(),
            "accepted stale owner or excessive image size");

    const auto frame1 = find(windows, name(parent, L'F')), frame2 = find(windows, name(parent, L'G'));
    const auto frameAgain = find(again, name(parent, L'F'));
    require(frame1 != windows.end() && frame2 != windows.end() && frameAgain != again.end() &&
            frame1->app != frame2->app && frame1->app != left->app && frameAgain->app == frame1->app,
            "anonymous hosted windows incorrectly grouped");
    const auto c = find(windows, name(parent, L'C')), d = find(windows, name(parent, L'D'));
    require(c != windows.end() && d != windows.end() && c->app != d->app &&
            c->app != left->app && d->app != left->app, "per-window app IDs ignored");
    const auto source = catalog.iconSources(c->app);
    require(source.size() == 1 && source[0].token == c->token && source[0].pid == child,
            "missing per-window source");
    DWORD_PTR ok{};
    require(SendMessageTimeoutW(source[0].hwnd, WM_APP + 2, 0, 0, SMTO_ABORTIFHUNG, 1500, &ok) && ok,
            "fixture app ID change failed");
    require(!catalog.activate(c->token), "accepted changed identity before refresh");
    const auto changed = catalog.scan();
    const auto updated = find(changed, name(parent, L'C'));
    require(updated != changed.end() && updated->app == d->app && updated->token != c->token &&
            catalog.iconSources(c->app).empty() && !catalog.activate(c->token),
            "stale app ID, token or icon source survived refresh");
    require(SendMessageTimeoutW(source[0].hwnd, WM_APP + 4, 0, 0, SMTO_ABORTIFHUNG, 1500, &ok) && ok,
            "fixture app ID restore failed");
    const auto restored = catalog.scan();
    const auto back = find(restored, name(parent, L'C'));
    require(back != restored.end() && back->app != c->app && back->token != c->token &&
            !catalog.activate(updated->token), "retired identity revived after an ID change");

    const auto switchTo = [&](HWND from, HWND target, std::uint64_t token) {
        SendMessageTimeoutW(from, WM_APP + 1, 0, 0, SMTO_ABORTIFHUNG, 500, nullptr);
        require(catalog.activate(token), "foreground activation rejected");
        waitFor([&] { return GetForegroundWindow() == target && !IsIconic(target); },
                "activation did not restore and foreground the selected window");
    };
    require(IsIconic(b), "cancelled activation queued a delayed restore");
    switchTo(a, b, right->token);
    const auto reordered = catalog.scan();
    const auto current = catalog.iconSources(left->app);
    require(find(reordered, second) != reordered.end() && current.size() == 2 && current[0].token == icon.token,
            "foreground change invalidated a live icon source");
    switchTo(b, a, left->token);
    PostMessageW(b, WM_CLOSE, 0, 0);
    waitFor([&] { return !IsWindow(b); }, "fixture window did not close");
    require(!catalog.activate(right->token), "accepted destroyed target before refresh");
    const auto refreshed = catalog.scan();
    const auto remaining = catalog.iconSources(left->app);
    require(find(refreshed, second) == refreshed.end() && !catalog.activate(right->token) &&
            remaining.size() == 1 && remaining[0].hwnd == a && remaining[0].token == left->token,
            "retired target survived refresh");
    ok = 0;
    require(SendMessageTimeoutW(a, WM_APP + 3, 0, 0, SMTO_ABORTIFHUNG, 1500, &ok) && ok,
            "fixture could not show owned dialog");
    const auto popup = GetWindow(a, GW_ENABLEDPOPUP);
    require(popup && popup != a && GetWindow(popup, GW_OWNER) == a, "missing enabled dialog");
    switchTo(a, popup, left->token);

    // A second controlled instance reuses both titles, including the closed
    // window's title. Group by executable, but never revive that retired token.
    require(catalog.launch(1), "second fixture launch failed");
    HWND duplicate{};
    waitFor([&] {
        const auto replacement = FindWindowW(L"VitraDockCatalogFixture", second.c_str());
        DWORD otherPid{};
        GetWindowThreadProcessId(replacement, &otherPid);
        if (!otherPid || otherPid == child || !IsWindowVisible(replacement)) return false;
        duplicate = replacement;
        return true;
    }, "missing duplicate-title fixture");
    Cleanup secondCleanup{duplicate};
    std::vector<Window> both;
    waitFor([&] {
        both = catalog.scan();
        return find(both, second) != both.end() && std::count_if(both.begin(), both.end(),
            [&](const Window& w) { return w.title == first; }) == 2;
    }, "duplicate fixture did not settle");
    const auto replacement = find(both, second);
    require(replacement != both.end() && replacement->app == right->app &&
            replacement->token != right->token && !catalog.activate(right->token),
            "duplicate title revived a retired window");
    require(std::count_if(both.begin(), both.end(), [&](const Window& w) {
        return w.title == first && w.app == left->app && w.token != left->token;
    }) == 1, "same-title processes did not retain distinct tokens");
    // Simulate reuse before a refresh, including the same PID, class and title.
    require(catalog.resolve(a).has_value(), "live fixture lost before invalidation");
    catalog.retire(a);
    const auto sources = catalog.iconSources(left->app);
    require(!catalog.resolve(left->token) && !catalog.activate(left->token) &&
            std::none_of(sources.begin(), sources.end(), [&](const auto& s) {
                return s.token == left->token;
            }), "destroyed target remained actionable until refresh");
    catalog.scan();
    const auto reused = catalog.resolve(a);
    require(reused && reused->token != left->token && !catalog.resolve(left->token) &&
            catalog.resolve(replacement->token), "recycled HWND inherited an old action");
    pinning(catalog, *replacement);
    std::puts("Dock catalog: explicit and hosted IDs, icon sources, modal focus, restore and stale tokens passed");
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    const bool profile = argc == 4 && std::wcscmp(argv[1], L"--pin-fixture") == 0 &&
                         (std::wcscmp(argv[3], L"P") == 0 || std::wcscmp(argv[3], L"Q") == 0);
    if (profile || (argc == 3 && std::wcscmp(argv[1], L"--fixture") == 0)) {
        const DWORD parent = std::wcstoul(argv[2], nullptr, 10);
        if (!parent || parent == ASFW_ANY) return 1;
        if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
        const int result = fixture(parent, profile ? argv[3][0] : 0);
        CoUninitialize();
        return result;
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
