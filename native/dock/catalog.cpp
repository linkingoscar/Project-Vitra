// Identity lookup and popup selection adapted from Atrium Desktop 8fda9ca:
// native/core/shell/task_model_windows.cpp:34-52,82-88,95-122,168-194,208-213
// native/core/shell/task_rules.h:84-98. MIT, see third-party/atrium/LICENSE.
// Copyright (c) 2026 wynter-yaxley and Atrium Desktop contributors
#include "catalog.h"
#include "app_index.h"
#include "identity.h"
#include "preview_recipient.h"
#include "vitra_grouping.h"

#include <appmodel.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <propsys.h>
#include <propkey.h>
#include <wrl/client.h>
#include <tlhelp32.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cwchar>
#include <map>
#include <set>
#include <string_view>
#include <utility>

static std::atomic<VgGroupingPolicy> groupingPolicy{};
static_assert(sizeof(VgGroupPath) == 16);

extern "C" void __cdecl vg_register_grouping(VgGroupingPolicy policy)
{
    // Installed before the Dock thread starts. Native-only users may omit
    // registration, and no later caller can replace the process-wide policy.
    VgGroupingPolicy empty{};
    if (policy) groupingPolicy.compare_exchange_strong(empty, policy);
}

namespace vitra::dock {
namespace {
using Id = std::uint64_t;
using Text = std::wstring_view;
using identity::same;

// Window metadata is untrusted. Read only the bounded app ID, never a relaunch
// command, display resource or icon path supplied by another window.
std::wstring windowModel(HWND hwnd)
{
    Microsoft::WRL::ComPtr<IPropertyStore> store;
    if (FAILED(SHGetPropertyStoreForWindow(hwnd, IID_PPV_ARGS(store.GetAddressOf()))) || !store)
        return {};
    wchar_t model[APPLICATION_USER_MODEL_ID_MAX_LENGTH + 1]{};
    PROPVARIANT value{};
    if (SUCCEEDED(store->GetValue(PKEY_AppUserModel_ID, &value)) &&
        value.vt == VT_LPWSTR && value.pwszVal) {
        const auto n = wcsnlen_s(value.pwszVal, ARRAYSIZE(model));
        if (n < ARRAYSIZE(model)) std::copy_n(value.pwszVal, n, model);
    }
    PropVariantClear(&value);
    return model;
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

    Id identify(Text file, Text model, Text package, Text type) const
    {
        // A shared executable (notably Edge hosting a web app) may publish
        // distinct per-window IDs. A claimed package alone cannot claim a pin.
        if (!model.empty() && !same(model, package)) {
            if (same(model, L"MSEdge") && (same(file, path[2]) || same(file, edge64))) return 2;
            if (!same(model, L"Microsoft.Windows.Explorer") || !same(file, path[1])) return 0;
        }
        // Explorer also hosts shell UI that is unrelated to folder windows.
        if ((same(type, L"CabinetWClass") || same(type, L"ExploreWClass")) && same(file, path[1])) return 1;
        if (same(file, edge64)) return 2;
        if (same(file, settings)) return 6;
        for (Id i = 2; i < path.size(); ++i)
            if (same(file, path[i])) return i;
        const auto family = package.substr(0, package.find(L'!'));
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
    FILETIME ownerCreated{}, created{};
    std::wstring file, model, package;

    bool matches(const Identity& other) const
    {
        return owner == other.owner && process == other.process &&
               CompareFileTime(&ownerCreated, &other.ownerCreated) == 0 &&
               CompareFileTime(&created, &other.created) == 0 &&
               same(file, other.file) && model == other.model && package == other.package;
    }
};

DWORD pid(HWND hwnd)
{
    DWORD id{};
    GetWindowThreadProcessId(hwnd, &id);
    return id;
}

struct Frame {
    DWORD owner;
    HWND core{};
};

BOOL CALLBACK findCore(HWND child, LPARAM context)
{
    auto& frame = *reinterpret_cast<Frame*>(context);
    wchar_t type[64]{};
    GetClassNameW(child, type, ARRAYSIZE(type));
    if (lstrcmpW(type, L"Windows.UI.Core.CoreWindow") != 0) return TRUE;
    const auto process = pid(child);
    if (!process || process == frame.owner) return TRUE;
    frame.core = child;
    return FALSE;
}

bool readProcess(Identity& id)
{
    HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id.process);
    if (!handle) return false;
    wchar_t file[32768], package[APPLICATION_USER_MODEL_ID_MAX_LENGTH + 1]{};
    DWORD count = ARRAYSIZE(file);
    UINT32 length = ARRAYSIZE(package);
    FILETIME exit{}, kernel{}, user{};
    const bool valid = GetProcessTimes(handle, &id.created, &exit, &kernel, &user) &&
                       QueryFullProcessImageNameW(handle, 0, file, &count);
    if (GetApplicationUserModelId(handle, &length, package) != ERROR_SUCCESS) package[0] = 0;
    CloseHandle(handle);
    if (!valid || !count) return false;
    id.file = identity::imagePath(std::wstring(file, count));
    id.package = package;
    if (id.model.empty()) id.model = id.package;
    if (id.owner == id.process) {
        id.ownerCreated = id.created;
    } else {
        handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id.owner);
        if (!handle) return false;
        const auto ok = GetProcessTimes(handle, &id.ownerCreated, &exit, &kernel, &user);
        CloseHandle(handle);
        if (!ok) return false;
    }
    return !id.file.empty();
}

struct Target {
    HWND hwnd{};
    Identity identity;
    Id app{}, token{};
    Id hint{}, policyRevision{}, bindingGeneration{};
    std::wstring type;
    bool retired{};
};

// Lazy and confined to one inventory pass. Record only children of tracked
// launches. No paths, command lines or handles are taken from the snapshot.
struct Parents {
    bool scanned{};
    std::map<DWORD, DWORD> links;

    void scan(const std::set<DWORD>& tracked)
    {
        scanned = true;
        const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE) return;
        struct Close { HANDLE h; ~Close() { CloseHandle(h); } } close{snapshot};
        PROCESSENTRY32W entry{sizeof(entry)};
        if (Process32FirstW(snapshot, &entry)) {
            do {
                if (tracked.contains(entry.th32ParentProcessID))
                    links.emplace(entry.th32ProcessID, entry.th32ParentProcessID);
            } while (Process32NextW(snapshot, &entry));
        }
    }
};

VgGroupPath pathView(const std::wstring& value)
{
    static_assert(sizeof(wchar_t) == sizeof(uint16_t));
    return {reinterpret_cast<const uint16_t*>(value.data()), uint32_t(value.size()), 0};
}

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

    auto& id = target.identity;
    id.process = id.owner = owner;
    id.model = windowModel(hwnd);
    Frame frame{owner};
    if (same(type, L"ApplicationFrameWindow")) {
        // Keep the top-level owner distinct from the hosted app. A minimized
        // frame can have no attached child and must not merge with other frames.
        EnumChildWindows(hwnd, findCore, reinterpret_cast<LPARAM>(&frame));
        if (frame.core) {
            id.process = pid(frame.core);
            if (!id.process || id.process == GetCurrentProcessId()) return false;
            if (id.model.empty()) id.model = windowModel(frame.core);
        }
    }
    if (!readProcess(id) || pid(hwnd) != owner ||
        (frame.core && (pid(frame.core) != id.process || !IsChild(hwnd, frame.core)))) return false;
    target.hwnd = hwnd;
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

HWND activationTarget(HWND owner, DWORD process)
{
    // Respect visible modal dialogs without redirecting a switch to another
    // process, an unrelated popup or a cloaked desktop.
    const auto usable = [=](HWND popup) {
        if (!popup || popup == owner || !IsWindowVisible(popup) || !IsWindowEnabled(popup) ||
            pid(popup) != process || GetAncestor(popup, GA_ROOTOWNER) != owner) return false;
        DWORD cloaked{};
        return FAILED(DwmGetWindowAttribute(popup, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) || !cloaked;
    };
    if (!IsWindowEnabled(owner)) {
        const auto enabled = GetWindow(owner, GW_ENABLEDPOPUP);
        if (usable(enabled)) return enabled;
    }
    const auto last = GetLastActivePopup(owner);
    return usable(last) ? last : owner;
}

} // namespace

struct Catalog::State {
    struct Binding {
        Launch pin;
        Id generation;
        std::map<DWORD, FILETIME> started;

        void remember(DWORD pid, FILETIME created)
        {
            if (!pid) return;
            if (started.size() >= 128) {
                // Keep no process handles. Drop finished/reused PIDs and bound
                // this hint table even for apps with many live processes.
                std::erase_if(started, [](const auto& entry) {
                    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.first);
                    if (!process) return true;
                    FILETIME birth{}, exit{}, kernel{}, user{};
                    const bool live = GetProcessTimes(process, &birth, &exit, &kernel, &user) &&
                        CompareFileTime(&birth, &entry.second) == 0 && !exit.dwHighDateTime && !exit.dwLowDateTime;
                    CloseHandle(process);
                    return !live;
                });
                if (started.size() >= 128) started.erase(started.begin());
            }
            started[pid] = created;
        }
    };
    std::map<Id, Binding> pins;
    Builtins builtins;
    Microsoft::WRL::ComPtr<IVirtualDesktopManager> desktops;
    std::map<std::wstring, Id, Ordinal> ids;
    std::vector<Target> targets;
    Id nextApp{256}, nextToken{1}, policyRevision{1};

    bool verifiedParent(const Binding& binding, const Identity& child, Parents& parents) const
    {
        if (binding.started.empty()) return false;
        const auto end = binding.pin.target.find_last_of(L'\\');
        if (end == std::wstring::npos || child.file.size() <= end || child.file[end] != L'\\' ||
            !same(Text(child.file).substr(0, end), Text(binding.pin.target).substr(0, end))) return false;
        if (!parents.scanned) {
            std::set<DWORD> tracked;
            for (const auto& entry : pins)
                for (const auto& process : entry.second.started) tracked.insert(process.first);
            parents.scan(tracked);
        }
        const auto it = parents.links.find(child.process);
        if (it == parents.links.end()) return false;
        const auto launch = binding.started.find(it->second);
        if (launch == binding.started.end() || CompareFileTime(&launch->second, &child.created) >= 0)
            return false;
        Identity parent;
        parent.process = parent.owner = it->second;
        return readProcess(parent) && parent.package.empty() &&
               CompareFileTime(&launch->second, &parent.created) == 0 && same(parent.file, binding.pin.target);
    }

    Id groupHint(const Identity& child, Parents& parents) const
    {
        const auto policy = groupingPolicy.load();
        if (!policy || pins.empty() || pins.size() > 40 || child.owner != child.process ||
            !child.model.empty() || !child.package.empty() || identity::sharedHost(child.file)) return 0;
        std::array<VgGroupPath, 40> paths{};
        std::array<Id, 40> choices{};
        uint32_t count{};
        for (const auto& [id, binding] : pins) {
            const auto& pin = binding.pin;
            if (pin.target.empty()) continue;
            // A direct path may belong to several argument or model variants.
            // Even an ineligible pin must take part in ambiguity detection.
            if (same(pin.target, child.file)) return 0;
            paths[count] = pathView(pin.target);
            if (pin.args.empty() && pin.model.empty() && !identity::sharedHost(pin.target)) {
                choices[count] = id;
                paths[count].verified_parent = verifiedParent(binding, child, parents);
            }
            ++count;
        }
        if (!count) return 0;
        const auto selected = policy(pathView(child.file), paths.data(), count);
        if (!selected || selected > count || !choices[selected - 1]) return 0;
        const auto id = choices[selected - 1];
        const auto& target = pins.at(id).pin.target;
        for (const auto& entry : pins)
            if (entry.first != id && same(target, entry.second.pin.target)) return 0;
        return id;
    }

    Id match(const Identity& info) const
    {
        // Prefer a process launched by this exact shortcut, then a published
        // package or a path + window ID. Don't guess between argument variants.
        Id best{};
        int score{};
        for (const auto& [id, binding] : pins) {
            const auto& pin = binding.pin;
            int rank{};
            if (pin.target.empty()) {
                if (!info.package.empty() && same(info.package, pin.model)) rank = 3;
            } else if (same(info.file, pin.target)) {
                const auto launched = binding.started.find(info.process);
                if (launched != binding.started.end() && CompareFileTime(&launched->second, &info.created) == 0 &&
                    (pin.model.empty() || info.model.empty() || same(pin.model, info.model))) return id;
                if (!pin.model.empty() && same(pin.model, info.model)) rank = 3;
                else if (pin.args.empty() && !identity::sharedHost(info.file) &&
                         info.model.empty() && pin.model.empty()) rank = 2;
            }
            if (rank > score) { best = id; score = rank; }
            else if (rank == score) best = 0;
        }
        return best;
    }

    const Target* lookup(Id token) const
    {
        const auto found = std::find_if(targets.begin(), targets.end(),
                                        [=](const Target& t) { return t.token == token; });
        if (found == targets.end() || found->retired) return nullptr;
        if (found->hint && found->policyRevision != policyRevision) return nullptr;
        if (found->bindingGeneration) {
            const auto binding = pins.find(found->app);
            if (binding == pins.end() || binding->second.generation != found->bindingGeneration) return nullptr;
        }
        return &*found;
    }

    const Target* current(Id token) const
    {
        const auto* target = lookup(token);
        if (!target) return nullptr;
        const auto hwnd = target->hwnd;
        Target now;
        if (!inspect(hwnd, desktops.Get(), now)) return nullptr;
        // COM may have pumped retirement, rebinding or a full rescan. Keep
        // only the non-recycled token and HWND across that call.
        target = lookup(token);
        if (!target || target->hwnd != hwnd || now.type != target->type ||
            !now.identity.matches(target->identity)) return nullptr;
        return target;
    }
};

Catalog::Catalog() : state(std::make_unique<State>())
{
    CoCreateInstance(CLSID_VirtualDesktopManager, nullptr, CLSCTX_INPROC_SERVER,
                     IID_PPV_ARGS(state->desktops.GetAddressOf()));
}

Catalog::~Catalog() = default;

bool Catalog::bind(std::map<Id, Launch> pins)
{
    bool changed = false;
    for (auto& [id, pin] : pins) {
        const auto old = state->pins.find(id);
        if (old != state->pins.end() && sameLaunch(old->second.pin, pin) &&
            old->second.pin.source == pin.source && old->second.pin.model == pin.model) continue;
        state->pins.insert_or_assign(id, State::Binding{std::move(pin), state->nextToken++});
        changed = true;
    }
    if (std::erase_if(state->pins, [&](const auto& pair) { return !pins.contains(pair.first); })) changed = true;
    if (changed) ++state->policyRevision;
    return changed;
}

Id Catalog::builtin(const Launch& pin) const
{
    if (!pin.args.empty() || (!pin.target.empty() && !same(pin.source, pin.target))) return 0;
    // A link pointing at a real EXE cannot claim a built-in by setting an ID.
    if (!pin.target.empty())
        return state->builtins.identify(pin.target, pin.model, {}, L"CabinetWClass");
    return state->builtins.identify({}, pin.model, pin.model, {});
}

std::wstring Catalog::pinSource(Id app, std::wstring* model) const
{
    // A helper is a switchable window, never a replacement launch target.
    std::vector<Id> candidates;
    for (const auto& t : state->targets)
        if (t.app == app && !t.hint && !t.retired) candidates.push_back(t.token);
    for (const auto token : candidates) {
        const auto* target = state->current(token);
        if (!target || target->app != app || target->hint) continue;
        const auto& id = target->identity;
        if (!id.package.empty()) return L"shell:AppsFolder\\" + id.package;
        if (!identity::sharedHost(id.file)) {
            if (model) *model = id.model;
            return id.file;
        }
    }
    return {};
}

void Catalog::retire(HWND window) noexcept
{
    // COM inspection can dispatch WinEvents on this STA. Do not invalidate
    // a scan's iterators, or query the HWND while handling destruction.
    for (auto& t : state->targets)
        if (t.hwnd == window) t.retired = true;
}

std::vector<Window> Catalog::scan(HWND priorForeground)
{
    Parents parents;
    std::vector<HWND> list;
    list.reserve(8192);
    EnumWindows(collect, reinterpret_cast<LPARAM>(&list));
    std::vector<Target> next;
    std::vector<Window> windows;
    std::set<Id> live;
    auto active = GetForegroundWindow();
    // Clicking the Dock transfers foreground before the button-up scan.
    if (active && pid(active) == GetCurrentProcessId() && IsWindow(priorForeground))
        active = priorForeground;
    for (const HWND hwnd : list) {
        Target item;
        if (!inspect(hwnd, state->desktops.Get(), item)) continue;
        wchar_t title[512]{};
        if (GetWindowTextW(hwnd, title, ARRAYSIZE(title)) <= 0) continue;
        const auto& info = item.identity;
        const auto old = std::find_if(state->targets.begin(), state->targets.end(), [&](const Target& t) {
            return !t.retired && t.hwnd == hwnd && t.type == item.type && t.identity.matches(info);
        });
        const bool anonymousFrame = info.model.empty() && same(item.type, L"ApplicationFrameWindow") &&
                                    info.owner == info.process;
        const auto direct = anonymousFrame ? 0 : state->match(info);
        const auto builtin = direct ? 0 : state->builtins.identify(info.file, info.model, info.package, item.type);
        item.policyRevision = state->policyRevision;
        if (!direct && !builtin && !anonymousFrame) {
            // A hint belongs to this exact HWND, process lifetime and binding
            // revision. Z-order changes need no FFI or ancestry lookup.
            item.hint = old != state->targets.end() && old->policyRevision == item.policyRevision
                      ? old->hint : state->groupHint(info, parents);
        }
        const auto pin = direct ? direct : item.hint;
        if (pin) item.bindingGeneration = state->pins.at(pin).generation;
        if (old != state->targets.end() && item.bindingGeneration == old->bindingGeneration &&
            (pin == old->app || (!pin && (old->app < 16 || old->app >= 256)))) {
            item.token = old->token;
            item.app = old->app;
        } else {
            item.token = state->nextToken++;
            item.app = pin ? pin : builtin;
            if (!item.app && info.model.empty() && (identity::sharedHost(info.file) || anonymousFrame)) {
                // Keep anonymous hosts stable only for the lifetime of this target.
                item.app = state->nextApp++;
            }
            if (!item.app) {
                const auto key = identity::groupKey(info.file, info.model, info.package);
                const auto [it, inserted] = state->ids.try_emplace(key, state->nextApp);
                if (inserted) ++state->nextApp;
                item.app = it->second;
            }
        }
        if (item.app >= 256) live.insert(item.app);
        auto label = info.file.substr(info.file.find_last_of(L"\\/") + 1);
        if (const auto dot = label.find_last_of(L'.'); dot != std::wstring::npos) label.resize(dot);
        windows.push_back({item.app, item.token, std::move(label), title,
                           active == hwnd || GetAncestor(active, GA_ROOTOWNER) == hwnd});
        next.push_back(std::move(item));
    }
    // A later COM call may have retired a token we copied earlier in this pass.
    std::set<Id> retired;
    for (const auto& old : state->targets)
        if (old.retired) retired.insert(old.token);
    if (!retired.empty()) {
        std::erase_if(next, [&](const Target& t) { return retired.contains(t.token); });
        std::erase_if(windows, [&](const Window& w) { return retired.contains(w.token); });
    }
    // Drop historical paths and mutable window IDs. Never recycle an app ID
    // that could still be referenced by an open menu or an icon job.
    std::erase_if(state->ids, [&](const auto& pair) { return !live.contains(pair.second); });
    state->targets = std::move(next);
    return windows;
}

std::optional<IconSource> Catalog::resolve(Id token) const
{
    if (const auto* t = state->current(token))
        return IconSource{t->app, t->token, t->hwnd, t->identity.owner};
    return {};
}

std::optional<IconSource> Catalog::resolve(HWND window) const
{
    for (const auto& t : state->targets)
        if (t.hwnd == window) return resolve(t.token);
    return {};
}

bool Catalog::activate(Id token, const std::function<bool(const IconSource&)>& approve, HWND expectedRecipient)
{
    const auto source = resolve(token);
    if (!source || (expectedRecipient && previewRecipient(*source) != expectedRecipient) ||
        (approve && !approve(*source)) || !state->lookup(token)) return false;
    const auto hwnd = source->hwnd;
    if (IsIconic(hwnd)) {
        if (expectedRecipient && previewRecipient(*source) != expectedRecipient) return false;
        if (!ShowWindowAsync(hwnd, SW_RESTORE)) return false;
    }
    const auto target = expectedRecipient ? previewRecipient(*source) : activationTarget(hwnd, source->pid);
    if (!target || (expectedRecipient && target != expectedRecipient) || pid(target) != source->pid ||
        !IsWindowEnabled(target) || !IsWindowVisible(target) || !state->lookup(token)) return false;
    return SetForegroundWindow(target) != FALSE || GetForegroundWindow() == target;
}

bool Catalog::launch(Id app, const std::function<bool()>& approve)
{
    if (auto it = state->pins.find(app); it != state->pins.end()) {
        // Shortcut/package resolution may dispatch messages and replace pins.
        const auto pin = it->second.pin;
        const auto revision = state->policyRevision;
        const auto current = [&] { return (!approve || approve()) && revision == state->policyRevision; };
        if (pin.target.empty()) return startPackaged(pin, current);
        DWORD pid{};
        FILETIME birth{};
        if (!startLaunch(pin, &pid, &birth, current)) return false;
        if (revision != state->policyRevision) return true;
        state->pins.at(app).remember(pid, birth);
        ++state->policyRevision;
        return true;
    }
    if (!app || app >= state->builtins.path.size() || (approve && !approve())) return false;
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

std::vector<IconSource> Catalog::iconSources(Id app) const
{
    // Foreground changes reorder EnumWindows. Keep the candidates stable.
    std::vector<IconSource> sources;
    for (const auto& t : state->targets) {
        if (!t.retired && t.app == app) sources.push_back({app, t.token, t.hwnd, t.identity.owner});
    }
    std::sort(sources.begin(), sources.end(), [](const auto& a, const auto& b) { return a.token < b.token; });
    if (const auto it = state->pins.find(app); it != state->pins.end()) {
        const auto& pin = it->second.pin;
        // Prefer the validated file or package even when no window exists.
        sources.insert(sources.begin(), {app, it->second.generation, nullptr, 0,
                                         pin.target.empty() ? pin.source : pin.target});
    }
    return sources;
}

} // namespace vitra::dock
