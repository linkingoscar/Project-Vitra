#include "catalog.h"

#include <appmodel.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <map>
#include <string_view>
#include <utility>

namespace vitra::dock {
namespace {
using Id = std::uint64_t;
using Text = std::wstring_view;

bool same(Text a, Text b)
{
    return a.size() == b.size() &&
           CompareStringOrdinal(a.data(), int(a.size()), b.data(), int(b.size()), TRUE) == CSTR_EQUAL;
}

std::wstring knownPath(REFKNOWNFOLDERID folder, const wchar_t* file)
{
    PWSTR base{};
    if (FAILED(SHGetKnownFolderPath(folder, KF_FLAG_DONT_VERIFY, nullptr, &base))) return {};
    std::wstring path(base);
    CoTaskMemFree(base);
    return path + file;
}

// The launch whitelist never accepts command lines, window titles or executable
// paths from other processes. Missing optional Windows components can fail safely.
struct Builtins {
    std::wstring edge64 = knownPath(FOLDERID_ProgramFiles, L"\\Microsoft\\Edge\\Application\\msedge.exe");
    std::wstring settings = knownPath(FOLDERID_Windows, L"\\ImmersiveControlPanel\\SystemSettings.exe");
    std::array<std::wstring, 9> path{
        L"",
        knownPath(FOLDERID_Windows, L"\\explorer.exe"),
        knownPath(FOLDERID_ProgramFilesX86, L"\\Microsoft\\Edge\\Application\\msedge.exe"),
        knownPath(FOLDERID_System, L"\\notepad.exe"),
        knownPath(FOLDERID_System, L"\\calc.exe"),
        knownPath(FOLDERID_System, L"\\mspaint.exe"),
        L"ms-settings:",
        knownPath(FOLDERID_LocalAppData, L"\\Microsoft\\WindowsApps\\wt.exe"),
        knownPath(FOLDERID_System, L"\\Taskmgr.exe")
    };

    Id identify(Text file, Text model, Text type) const
    {
        // Explorer also hosts shell UI that is unrelated to folder windows.
        if ((same(type, L"CabinetWClass") || same(type, L"ExploreWClass")) && same(file, path[1])) return 1;
        if (same(file, edge64)) return 2;
        if (same(file, settings)) return 6;
        for (Id i = 2; i < path.size(); ++i)
            if (same(file, path[i])) return i;
        const auto family = model.substr(0, model.find(L'!'));
        if (same(family, L"Microsoft.WindowsNotepad_8wekyb3d8bbwe")) return 3;
        if (same(family, L"Microsoft.WindowsCalculator_8wekyb3d8bbwe")) return 4;
        if (same(family, L"Microsoft.Paint_8wekyb3d8bbwe")) return 5;
        if (same(family, L"windows.immersivecontrolpanel_cw5n1h2txyewy")) return 6;
        if (same(family, L"Microsoft.WindowsTerminal_8wekyb3d8bbwe")) return 7;
        return 0;
    }
};

struct Identity {
    DWORD owner{}, process{};
    FILETIME created{};
    std::wstring file, model;

    bool matches(const Identity& other) const
    {
        return owner == other.owner && process == other.process &&
               CompareFileTime(&created, &other.created) == 0 &&
               file == other.file && model == other.model;
    }
};

DWORD pid(HWND hwnd)
{
    DWORD id{};
    GetWindowThreadProcessId(hwnd, &id);
    return id;
}

BOOL CALLBACK findCore(HWND child, LPARAM context)
{
    wchar_t type[64]{};
    GetClassNameW(child, type, ARRAYSIZE(type));
    if (lstrcmpW(type, L"Windows.UI.Core.CoreWindow") != 0) return TRUE;
    *reinterpret_cast<DWORD*>(context) = pid(child);
    return FALSE;
}

struct Target {
    HWND hwnd{};
    Identity identity;
    Id app{}, token{};
    std::wstring type;
};

bool inspect(HWND hwnd, IVirtualDesktopManager* desktops, Target& target)
{
    const auto owner = pid(hwnd);
    if (!owner || owner == GetCurrentProcessId() || !IsWindowVisible(hwnd) ||
        hwnd == GetShellWindow() || hwnd == GetDesktopWindow()) return false;
    const auto style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((style & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) ||
        (GetWindow(hwnd, GW_OWNER) && !(style & WS_EX_APPWINDOW))) return false;
    wchar_t type[128]{};
    if (!GetClassNameW(hwnd, type, ARRAYSIZE(type))) return false;
    for (auto ignored : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd", L"Progman", L"WorkerW",
                         L"Windows.Internal.Shell.TabProxyWindow", L"#32768"})
        if (same(type, ignored)) return false;
    DWORD cloaked{};
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked)
        return false;
    BOOL current{};
    if (desktops && SUCCEEDED(desktops->IsWindowOnCurrentVirtualDesktop(hwnd, &current)) && !current)
        return false;

    // On older packaged apps the top-level process only hosts the app frame.
    auto process = owner;
    if (same(type, L"ApplicationFrameWindow")) {
        process = 0;
        EnumChildWindows(hwnd, findCore, reinterpret_cast<LPARAM>(&process));
        if (!process || process == GetCurrentProcessId()) return false;
    }
    HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process);
    if (!handle) return false;
    wchar_t file[32768], model[512]{};
    DWORD count = ARRAYSIZE(file);
    UINT32 length = ARRAYSIZE(model);
    FILETIME created{}, exit{}, kernel{}, user{};
    const bool valid = GetProcessTimes(handle, &created, &exit, &kernel, &user) &&
                       QueryFullProcessImageNameW(handle, 0, file, &count);
    if (GetApplicationUserModelId(handle, &length, model) != ERROR_SUCCESS) model[0] = 0;
    CloseHandle(handle);
    if (!valid || !count || pid(hwnd) != owner) return false;
    target.hwnd = hwnd;
    target.identity = {owner, process, created, std::wstring(file, count), model};
    target.type = type;
    return true;
}

struct Ordinal {
    bool operator()(const std::wstring& left, const std::wstring& right) const
    {
        return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    }
};

BOOL CALLBACK collect(HWND hwnd, LPARAM context)
{
    // Keep allocations and shell/COM work out of the enumeration callback.
    auto& list = *reinterpret_cast<std::vector<HWND>*>(context);
    if (list.size() == list.capacity()) return FALSE;
    list.push_back(hwnd);
    return TRUE;
}

} // namespace

struct Catalog::State {
    Builtins builtins;
    Microsoft::WRL::ComPtr<IVirtualDesktopManager> desktops;
    std::map<std::wstring, Id, Ordinal> ids;
    std::vector<Target> targets;
    Id nextApp{256}, nextToken{1};

    bool current(const Target& target) const
    {
        Target now;
        return inspect(target.hwnd, desktops.Get(), now) && now.type == target.type &&
               now.identity.matches(target.identity);
    }
};

Catalog::Catalog() : state(std::make_unique<State>())
{
    CoCreateInstance(CLSID_VirtualDesktopManager, nullptr, CLSCTX_INPROC_SERVER,
                     IID_PPV_ARGS(state->desktops.GetAddressOf()));
}

Catalog::~Catalog() = default;

std::vector<Window> Catalog::scan()
{
    std::vector<HWND> list;
    list.reserve(8192);
    EnumWindows(collect, reinterpret_cast<LPARAM>(&list));
    std::vector<Target> next;
    std::vector<Window> windows;
    const auto active = GetForegroundWindow();
    for (const HWND hwnd : list) {
        Target item;
        if (!inspect(hwnd, state->desktops.Get(), item)) continue;
        wchar_t title[512]{};
        if (GetWindowTextW(hwnd, title, ARRAYSIZE(title)) <= 0) continue;
        const auto& info = item.identity;
        item.app = state->builtins.identify(info.file, info.model, item.type);
        if (!item.app) {
            const auto& key = info.model.empty() ? info.file : info.model;
            const auto [it, inserted] = state->ids.try_emplace(key, state->nextApp);
            if (inserted) ++state->nextApp;
            item.app = it->second;
        }
        const auto old = std::find_if(state->targets.begin(), state->targets.end(), [&](const Target& t) {
            return t.hwnd == hwnd && t.type == item.type && t.identity.matches(info);
        });
        item.token = old == state->targets.end() ? state->nextToken++ : old->token;
        auto label = info.file.substr(info.file.find_last_of(L"\\/") + 1);
        if (const auto dot = label.find_last_of(L'.'); dot != std::wstring::npos) label.resize(dot);
        windows.push_back({item.app, item.token, std::move(label), title,
                           active == hwnd || GetAncestor(active, GA_ROOTOWNER) == hwnd});
        next.push_back(std::move(item));
    }
    state->targets = std::move(next);
    return windows;
}

bool Catalog::activate(Id token)
{
    const auto found = std::find_if(state->targets.begin(), state->targets.end(),
                                    [=](const Target& t) { return t.token == token; });
    if (found == state->targets.end() || !state->current(*found)) return false;
    const auto hwnd = found->hwnd;
    if (IsIconic(hwnd) && !ShowWindowAsync(hwnd, SW_RESTORE)) return false;
    auto target = GetLastActivePopup(hwnd);
    if (!target || !IsWindowVisible(target) || pid(target) != found->identity.owner) target = hwnd;
    if (pid(target) != found->identity.owner || !IsWindowEnabled(target)) return false;
    return SetForegroundWindow(target) != FALSE || GetForegroundWindow() == target;
}

bool Catalog::launch(Id app)
{
    if (!app || app >= state->builtins.path.size()) return false;
    auto path = state->builtins.path[app];
    if (app == 2 && (path.empty() || GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES))
        path = state->builtins.edge64;
    if (path.empty()) return false;
    SHELLEXECUTEINFOW action{sizeof(action)};
    action.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
    action.lpVerb = L"open";
    action.nShow = SW_SHOWNORMAL;
#ifdef VITRA_DOCK_CATALOG_TEST
    // Only the dedicated test executable links this replacement for Explorer.
    if (app != 1) return false;
    wchar_t fixture[32768]{};
    const DWORD length = GetModuleFileNameW(nullptr, fixture, ARRAYSIZE(fixture));
    if (!length || length >= ARRAYSIZE(fixture)) return false;
    path = fixture;
    const auto args = L"--fixture " + std::to_wstring(GetCurrentProcessId());
    action.lpParameters = args.c_str();
#endif
    action.lpFile = path.c_str();
    return ShellExecuteExW(&action) != FALSE;
}

HICON Catalog::icon(Id app, int pixels)
{
    if (pixels < 1 || pixels > 512) return nullptr;
    for (const auto& t : state->targets) {
        if (t.app != app || !state->current(t)) continue;
        DWORD_PTR result{};
        SendMessageTimeoutW(t.hwnd, WM_GETICON, ICON_BIG, 0,
                            SMTO_ABORTIFHUNG | SMTO_BLOCK | SMTO_ERRORONEXIT, 30, &result);
        auto image = reinterpret_cast<HICON>(result ? result : GetClassLongPtrW(t.hwnd, GCLP_HICON));
        if (!image) image = reinterpret_cast<HICON>(GetClassLongPtrW(t.hwnd, GCLP_HICONSM));
        if (image) return static_cast<HICON>(CopyImage(image, IMAGE_ICON, pixels, pixels, 0));
    }
    return nullptr;
}

} // namespace vitra::dock
