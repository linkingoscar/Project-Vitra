// ConnectedDisplays and ResolveDisplay adapted from Atrium Desktop 8fda9ca,
// native/core/shell/displays.cpp, MIT. Copyright (c) 2026 wynter-yaxley
// and Atrium Desktop contributors.
#include "displays.h"
#include "display_profile.h"
#include "profile_directory.h"
#include "reliability/display_paths.h"
#include "vitra_preferences.h"
#include "../i9/contracts.h"
#include <shellscalingapi.h>
#include <array>
#include <limits>
#include <span>
#include <algorithm>
#include <string>

namespace vitra::dock {
namespace {
constexpr auto group = L"Vitra.DisplayGroup";
uint64_t keyFor(std::wstring_view id)
{
    // File-name discriminator only, never used for authorization.
    uint64_t key = 14695981039346656037ull;
    for (const auto c : id) key = (key ^ towupper(c)) * 1099511628211ull;
    return key ? key : 1;
}

bool collectPaths(std::vector<Screen>& screens)
{
    // One snapshot for all monitors. Retry only a bounded size race on hotplug.
    for (int attempt = 0; attempt < 3; ++attempt) {
        UINT32 n{}, m{};
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &n, &m) != ERROR_SUCCESS ||
            !n || !m || n > 1024 || m > 4096) return false;
        std::vector<DISPLAYCONFIG_PATH_INFO> paths(n);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(m);
        const auto result = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &n, paths.data(), &m, modes.data(), nullptr);
        if (result == ERROR_INSUFFICIENT_BUFFER) continue;
        if (result != ERROR_SUCCESS) return false;
        modes.resize(m);
        paths.resize(n);
        for (const auto& path : paths) {
            const auto pos = sourcePosition(path, modes);
            if (!pos) return false;
            DISPLAYCONFIG_TARGET_DEVICE_NAME name{};
            name.header = {DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof(name),
                           path.targetInfo.adapterId, path.targetInfo.id};
            DisplayPath route{path.targetInfo.adapterId, path.targetInfo.id};
            if (DisplayConfigGetDeviceInfo(&name.header) == ERROR_SUCCESS) {
                if (*name.monitorDevicePath) route.interfaceKey = keyFor(name.monitorDevicePath);
                if (name.flags.edidIdsValid)
                    route.model = (DWORD(name.edidManufactureId) << 16) | name.edidProductCodeId;
            }
            for (auto& screen : screens)
                if (screen.monitor.left == pos->x && screen.monitor.top == pos->y)
                    screen.paths.push_back(route);
        }
        return true;
    }
    return false;
}
} // namespace

std::vector<Screen> connectedDisplays()
{
    std::vector<Screen> displays;
    const auto complete = EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        if (!GetMonitorInfoW(monitor, &info)) return FALSE;
        std::wstring id = info.szDevice;
        DISPLAY_DEVICEW device{sizeof(device)};
        for (DWORD i = 0; EnumDisplayDevicesW(info.szDevice, i, &device, EDD_GET_DEVICE_INTERFACE_NAME); ++i) {
            if (device.DeviceID[0] && (!i || (device.StateFlags & DISPLAY_DEVICE_ACTIVE))) {
                id = device.DeviceID;
                if (device.StateFlags & DISPLAY_DEVICE_ACTIVE) break;
            }
            device = {sizeof(device)};
        }
        auto& list = *reinterpret_cast<std::vector<Screen>*>(data);
        const std::wstring name = info.szDevice;
        const auto pos = name.find(L"DISPLAY");
        UINT dx{}, dy{};
        if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dx, &dy))) dx = 0;
        list.push_back({monitor, keyFor(id), (info.dwFlags & MONITORINFOF_PRIMARY) != 0,
                        pos == name.npos ? name : L"屏幕 " + name.substr(pos + 7),
                        info.rcMonitor, info.rcWork, dx});
        return TRUE;
    }, reinterpret_cast<LPARAM>(&displays));
    const bool valid = complete && collectPaths(displays);
    for (auto& screen : displays) screen.incomplete = !valid || screen.paths.empty();
    return displays;
}

namespace {
uint64_t savedHome()
{
    const auto dir = profileDirectory();
    if (dir.empty()) return 0;
    const auto file = CreateFileW((dir / L"displays.v1").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                  OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) return 0;
    uint64_t key{};
    DWORD read{};
    BY_HANDLE_FILE_INFORMATION info{};
    const bool ok = GetFileInformationByHandle(file, &info) && !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
        !info.nFileSizeHigh && info.nFileSizeLow == sizeof(key) &&
        ReadFile(file, &key, sizeof(key), &read, nullptr) && read == sizeof(key);
    CloseHandle(file);
    return ok ? key : 0;
}

bool saveHome(uint64_t before, uint64_t after)
{
    const auto bytes = [](const uint64_t& key) -> std::span<const uint8_t> {
        return key ? std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&key), sizeof(key)) :
                     std::span<const uint8_t>{};
    };
    return preferences::replace(VG_DISPLAYS, bytes(before), bytes(after));
}

HWND panelOf(DWORD pid)
{
    HWND panel{};
    while ((panel = FindWindowExW(nullptr, panel, L"VitraDockPanel", nullptr))) {
        DWORD other{};
        GetWindowThreadProcessId(panel, &other);
        if (pid && pid == other) return panel;
    }
    return nullptr;
}

// Immutable for one channel. Monitor handles and screen origins can differ
// between processes. Match the route and physical extent on each side.
struct Route {
    DisplayPath path;
    UINT dpi;
    LONG width, height;
    bool hasPath;
    bool matches(const Screen& s) const
    {
        if (dpi != s.dpi || width != s.monitor.right - s.monitor.left ||
            height != s.monitor.bottom - s.monitor.top || s.paths.size() != size_t(hasPath)) return false;
        if (!hasPath) return true;
        const auto& p = s.paths.front();
        return p.adapter.LowPart == path.adapter.LowPart && p.adapter.HighPart == path.adapter.HighPart &&
               p.target == path.target && p.interfaceKey == path.interfaceKey && p.model == path.model;
    }
};

// A fresh anonymous channel for each process instance. Only its intended
// child inherits it. No acknowledgements are shared between siblings.
struct Signals {
    uint64_t key;
    UINT_PTR groupId;
    DWORD coordinator;
    HANDLE stopMapping;
    Route route;
    LONG64 topology;
    volatile LONG64 reportedTopology;
    volatile LONG64 beat;
    volatile LONG terminal;
    volatile LONG confirmed;
    volatile LONG ready; // PID of the UI that completed startup
    volatile LONG detached; // topology loss, not the user choosing Exit
    volatile LONG edge; // 1 + Dock edge, zero unavailable, negative if protected
    volatile LONG hub;
};

LONG read(volatile LONG& field) { return InterlockedCompareExchange(&field, 0, 0); }
LONG64 read(volatile LONG64& field) { return InterlockedCompareExchange64(&field, 0, 0); }

// Every worker maps the same word. A positive value stops capture even
// while the coordinator is waiting to release it. Preserve the trigger
// tick in the low DWORD across lost or delayed window messages.
constexpr LONG64 exiting = LONG64{1} << 62;
constexpr LONG64 released = (std::numeric_limits<LONG64>::min)();
constexpr LONG maxRound = 0x3fffffff;
LONG roundOf(LONG64 word) { return LONG((uint64_t(word) >> 32) & maxRound); }

LONG64 latch(volatile LONG64* signal, bool explicitRequest)
{
    auto before = read(*signal);
    const auto tick = DWORD(GetTickCount64());
    for (;;) {
        // A passive satellite adopting an old stop must not re-enter on
        // behalf of its user. An explicit F4 supersedes a pending exit.
        if (before > 0 && (!(before & exiting) || !explicitRequest)) return before;
        const auto previous = roundOf(before);
        const auto next = previous == maxRound ? 1 : previous + 1;
        const auto value = (LONG64(next) << 32) | tick;
        const auto other = InterlockedCompareExchange64(signal, value, before);
        if (other == before) return value;
        // A competing request can be adopted. If release won instead,
        // issue a fresh stop against the released word.
        before = other;
    }
}

// An incomplete child command line must never silently open the main
// profile. Inspect the inherited channel before Rust can create a journal.
bool verifiedOwner()
{
    const auto& s = displaySelector();
    if (!s.valid) return false;
    if (!s.key) return true;
    const auto owner = reinterpret_cast<HWND>(s.owner);
    DWORD pid{};
    if (!GetWindowThreadProcessId(owner, &pid) || panelOf(pid) != owner ||
        UINT_PTR(GetPropW(owner, group)) != s.group) return false;
    auto* state = static_cast<Signals*>(MapViewOfFile(HANDLE(s.channel), FILE_MAP_READ | FILE_MAP_WRITE,
                                                    0, 0, sizeof(Signals)));
    if (!state) return false;
    const bool valid = state->key == s.key && state->groupId == s.group && state->coordinator == pid &&
                       state->stopMapping && state->topology > 0 && !read(state->terminal);
    UnmapViewOfFile(state);
    return valid;
}

HANDLE startDock(HWND parent, uint64_t key, UINT_PTR generation, HANDLE channel, HANDLE stopMapping)
{
    wchar_t exe[32768]{}, args[168]{};
    const auto n = GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
    if (!n || n >= ARRAYSIZE(exe)) return nullptr;
    swprintf_s(args, L" --solid --display=%016llx --owner=%llu --group=%llu --channel=%llu",
               key, UINT_PTR(parent), generation, UINT_PTR(channel));
    auto command = L"\"" + std::wstring(exe) + L"\"" + args;
    SIZE_T length{};
    InitializeProcThreadAttributeList(nullptr, 1, 0, &length);
    if (!length) return nullptr;
    std::vector<BYTE> storage(length);
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &length)) return nullptr;
    PROCESS_INFORMATION process{};
    HANDLE inherited[]{channel, stopMapping};
    const bool ok = UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                              inherited, sizeof(inherited), nullptr, nullptr) &&
        CreateProcessW(exe, command.data(), nullptr, nullptr, TRUE, EXTENDED_STARTUPINFO_PRESENT,
                       nullptr, nullptr, &startup.StartupInfo, &process);
    DeleteProcThreadAttributeList(startup.lpAttributeList);
    if (!ok) return nullptr;
    CloseHandle(process.hThread);
    return process.hProcess;
}

void append(std::wstring& line, const std::wstring& label)
{
    if (!line.empty()) line += L"、";
    line += label;
}
} // namespace

struct Displays::Channel {
    HANDLE mapping{};
    Signals* state{};
    bool open(HANDLE handle)
    {
        if (!handle || handle == INVALID_HANDLE_VALUE) return false;
        state = static_cast<Signals*>(MapViewOfFile(handle, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(Signals)));
        if (!state) return false;
        mapping = handle;
        return true;
    }
    ~Channel() {
        if (state) UnmapViewOfFile(state);
        if (mapping) CloseHandle(mapping);
    }
};

struct Displays::Child {
    std::unique_ptr<Channel> channel;
    HANDLE process{};
    ULONGLONG started{}, retryAt{}, closingAt{}, joined{}, advancedAt{};
    LONG64 sequence{};
    bool wanted{}, gaveUp{}, dismissed{};
    unsigned attempts{};
    std::wstring label;
    bool attached() const
    {
        if (!wanted || !process || closingAt || !channel ||
            WaitForSingleObject(process, 0) != WAIT_TIMEOUT) return false;
        auto& s = *channel->state;
        const auto pid = DWORD(read(s.ready));
        return pid && pid == GetProcessId(process) && !read(s.terminal) && !read(s.detached);
    }
    bool responsive(ULONGLONG now)
    {
        if (!attached()) return false;
        auto& s = *channel->state;
        const auto heartbeat = read(s.beat);
        if (!heartbeat || heartbeat < sequence || read(s.reportedTopology) != s.topology) return false;
        if (heartbeat > sequence) {
            sequence = heartbeat;
            advancedAt = now; // the receiver's monotonic clock, never the sender's
        }
        return i9::freshHeartbeat(now, advancedAt);
    }
    void release()
    {
        if (process) CloseHandle(process);
        process = nullptr;
        sequence = 0;
        advancedAt = 0;
        channel.reset();
    }
    ~Child() { release(); }
};

Displays::Displays(Screens screens, Clock clock, Wake notify) : profile(Profile::startup()),
    enumerate(screens ? screens : connectedDisplays), heartbeatClock(clock), wake(notify) {}

namespace {
bool sameRoute(const DisplayPath& a, const DisplayPath& b)
{
    return a.adapter.LowPart == b.adapter.LowPart && a.adapter.HighPart == b.adapter.HighPart &&
           a.target == b.target;
}

const ScreenMatch* primaryOf(const DisplayTopology& scan)
{
    const ScreenMatch* primary{};
    for (const auto& match : scan.matches) {
        if (!match.screen.primary) continue;
        if (primary) return nullptr;
        primary = &match;
    }
    return primary;
}
} // namespace

DisplayTopology identifyDisplays(uint64_t revision, std::vector<Screen> screens, std::span<const Screen> history)
{
    DisplayTopology result{revision};
    for (auto& screen : screens) result.matches.push_back({std::move(screen)});
    for (auto& match : result.matches) {
        const auto& screen = match.screen;
        auto& state = match.identity;
        if (!screen.handle || !screen.key || screen.incomplete) state = ScreenIdentity::Incomplete;
        for (const auto& route : screen.paths) {
            if (!route.interfaceKey) state = ScreenIdentity::Incomplete;
            else if (route.interfaceKey != screen.key) state = ScreenIdentity::Rebind;
        }
        if (screen.paths.size() > 1) state = ScreenIdentity::Clone;
        for (const auto& other : result.matches) {
            if (&other == &match) continue;
            if (other.screen.key == screen.key || other.screen.handle == screen.handle)
                state = ScreenIdentity::Collision;
            for (const auto& a : screen.paths)
                for (const auto& b : other.screen.paths)
                    if (sameRoute(a, b) || (a.interfaceKey && a.interfaceKey == b.interfaceKey))
                        state = ScreenIdentity::Collision;
        }

        // Identical models and reused ports can suggest a rebind but cannot
        // establish continuity. Never pick the first historical candidate.
        unsigned exact{};
        for (const auto& old : history) {
            if (!old.key) continue;
            const bool sameKey = screen.key == old.key;
            bool candidate = sameKey;
            if (sameKey) ++exact;
            for (const auto& a : screen.paths) {
                if (a.interfaceKey == old.key) candidate = true;
                for (const auto& b : old.paths) {
                    const bool sameModel = a.model && a.model == b.model;
                    const bool sameInterface = a.interfaceKey && a.interfaceKey == b.interfaceKey;
                    if (sameInterface || sameModel || sameRoute(a, b)) candidate = true;
                    if (state == ScreenIdentity::Unique &&
                        ((sameInterface && !sameKey) || (sameKey &&
                         ((a.model && b.model && !sameModel) ||
                          (a.interfaceKey && b.interfaceKey && !sameInterface)))))
                        state = ScreenIdentity::Rebind;
                }
            }
            if (candidate) match.candidates.push_back(old.key);
        }
        if (state == ScreenIdentity::Unique && (exact > 1 || (!exact && !match.candidates.empty())))
            state = ScreenIdentity::Rebind;
        std::sort(match.candidates.begin(), match.candidates.end());
        match.candidates.erase(std::unique(match.candidates.begin(), match.candidates.end()), match.candidates.end());
    }
    return result;
}

HMONITOR DisplayTopology::resolve(uint64_t home, uint64_t satellite) const
{
    const auto key = satellite ? satellite : home;
    if (key) {
        for (const auto& match : matches)
            if (match.screen.key == key)
                return match.identity == ScreenIdentity::Unique ? match.screen.handle : nullptr;
    }
    const auto primary = primaryOf(*this);
    return !satellite && primary && primary->identity == ScreenIdentity::Unique ? primary->screen.handle : nullptr;
}

HMONITOR resolveScreen(const std::vector<Screen>& screens, uint64_t home, uint64_t satellite)
{
    return identifyDisplays(0, screens).resolve(home, satellite);
}

bool Displays::start(HWND owner)
{
    if (!verifiedOwner()) return false;
    uiThread = GetCurrentThreadId();
    input = owner;
    if (const auto key = displayKey()) {
        wchar_t name[64]{};
        swprintf_s(name, L"Local\\VitraDock-display-%016llx", key);
        instance = CreateMutexW(nullptr, FALSE, name);
        if (!instance || GetLastError() == ERROR_ALREADY_EXISTS) return false;
        const auto& selected = displaySelector();
        parent = reinterpret_cast<HWND>(selected.owner);
        generation = selected.group;
        const auto channel = HANDLE(selected.channel);
        DWORD pid{};
        if (!parent || !GetWindowThreadProcessId(parent, &pid) || panelOf(pid) != parent) return false;
        ownerProcess = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!ownerProcess || !generation || UINT_PTR(GetPropW(parent, group)) != generation) return false;
        incoming = std::make_unique<Channel>();
        if (!incoming->open(channel) || incoming->state->key != key ||
            incoming->state->groupId != generation || incoming->state->coordinator != pid ||
            !openSignal(incoming->state->stopMapping)) return false;
        terminal = &incoming->state->terminal;
        if (requested() < 0) return false;
        SetHandleInformation(channel, HANDLE_FLAG_INHERIT, 0);
    } else {
        if (!openSignal(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                                           0, sizeof(LONG64), nullptr))) return false;
        home = profile->managed ? profile->links.home : savedHome();
        if (home) {
            generation = GetTickCount64() | 1;
            if (!SetPropW(input, group, HANDLE(generation))) return false;
        }
    }
    refresh(false);
    return current != nullptr;
}

bool Displays::openSignal(HANDLE mapping)
{
    if (!mapping || mapping == INVALID_HANDLE_VALUE) return false;
    stopMapping = mapping;
    if (!SetHandleInformation(mapping, HANDLE_FLAG_INHERIT, 0)) return false;
    signal = static_cast<LONG64*>(MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(LONG64)));
    return signal != nullptr;
}

bool Displays::configure()
{
    if (displayKey()) return false;
    uint64_t next{};
    if (!home) {
        const auto candidate = identifyDisplays(scan.revision + 1, enumerate());
        const auto primary = primaryOf(candidate);
        if (!primary || primary->identity != ScreenIdentity::Unique) return false;
        next = primary->screen.key;
    }
    if (next) {
        generation = GetTickCount64() | 1;
        if (!SetPropW(input, group, HANDLE(generation))) return false;
    }
    if (!(profile->managed ? setHome(next) : saveHome(home, next))) {
        if (next) RemovePropW(input, group);
        return false;
    }
    if (!next) RemovePropW(input, group);
    home = next;
    refresh(true);
    return true;
}

void Displays::refresh(bool spawn)
{
    scan = profile->links.classify(scan.revision + 1, enumerate());
    current = scan.resolve(home, displayKey());
    if (parent) {
        route();
        if (quarantine) current = nullptr;
        // A satellite may notice a short disconnect on its own, after the
        // coordinator has already seen the monitor come back. Its ordinary
        // WM_CLOSE still exits with code zero. Remember why it had to exit.
        if (!current && incoming) {
            InterlockedExchange(&incoming->state->detached, 1);
            InterlockedExchange(terminal, 1);
        }
        return;
    }
    const bool resolved = home && current;
    // Keep the local panel accessible on a single primary even if a clone
    // prevents selecting profiles. No children or preference writes here.
    if (!current)
        if (const auto primary = primaryOf(scan)) current = primary->screen.handle;
    route();
    const bool groupResolved = resolved && !quarantine;
    spawnAllowed = spawn && groupResolved;
    for (auto& [key, child] : running) {
        const auto other = scan.resolve(0, key);
        const bool wanted = groupResolved && other && other != current;
        if (!wanted) stop(*child);
        if (child->wanted != wanted) {
            child->attempts = 0;
            child->retryAt = 0;
            child->gaveUp = false;
            child->dismissed = false;
            if (wanted) child->joined = GetTickCount64();
        }
        child->wanted = wanted;
    }
    if (!groupResolved) return;
    for (const auto& match : scan.matches) {
        const auto& screen = match.screen;
        if (match.identity != ScreenIdentity::Unique || screen.handle == current) continue;
        auto& child = running[screen.key];
        if (!child) {
            child = std::make_unique<Child>();
            child->joined = GetTickCount64();
        }
        // An unchanged rescan does not invalidate the entry. A changed
        // physical route needs a fresh channel and a new UI receipt.
        if (child->channel && !child->channel->state->route.matches(screen)) stop(*child);
        child->wanted = true;
        child->label = screen.label.empty() ? L"副屏" : screen.label;
    }
}

void Displays::launch(Child& child, uint64_t key)
{
    child.started = GetTickCount64();
    child.closingAt = 0;
    ++child.attempts;
    const auto match = std::find_if(scan.matches.begin(), scan.matches.end(), [key](const ScreenMatch& item) {
        return item.identity == ScreenIdentity::Unique && item.screen.key == key;
    });
    if (match == scan.matches.end()) return;
    const auto& screen = match->screen;
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    const auto mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, sizeof(Signals), nullptr);
    auto channel = std::make_unique<Channel>();
    if (!channel->open(mapping)) {
        if (mapping) CloseHandle(mapping);
        return;
    }
    auto& s = *channel->state;
    s.key = key;
    s.groupId = generation;
    s.coordinator = GetCurrentProcessId();
    s.route = {screen.paths.empty() ? DisplayPath{} : screen.paths.front(), screen.dpi,
               screen.monitor.right - screen.monitor.left, screen.monitor.bottom - screen.monitor.top,
               !screen.paths.empty()};
    s.topology = LONG64(scan.revision);
    HANDLE inherited{};
    if (!DuplicateHandle(GetCurrentProcess(), stopMapping, GetCurrentProcess(), &inherited,
                         0, TRUE, DUPLICATE_SAME_ACCESS)) return;
    s.stopMapping = inherited;
    child.process = startDock(input, key, generation, mapping, inherited);
    CloseHandle(inherited);
    SetHandleInformation(mapping, HANDLE_FLAG_INHERIT, 0);
    if (child.process) child.channel = std::move(channel);
}

bool Displays::connected() const
{
    return current && (!parent || (requested() >= 0 && UINT_PTR(GetPropW(parent, group)) == generation &&
                                   WaitForSingleObject(ownerProcess, 0) == WAIT_TIMEOUT));
}

LONG Displays::requested() const
{
    if (!incoming || !signal) return 0;
    if (read(*terminal)) return -1;
    const auto word = read(*signal);
    return word > 0 ? roundOf(word) : 0;
}

bool Displays::presentationRequested() const
{
    if (parent || !signal || active) return false;
    const auto word = read(*signal);
    return word > 0 && roundOf(word) != round;
}

void Displays::ready()
{
    if (!incoming || uiThread != GetCurrentThreadId()) return;
    heartbeat();
    InterlockedExchange(&incoming->state->ready, LONG(GetCurrentProcessId()));
}

void Displays::heartbeat()
{
    if (!incoming || uiThread != GetCurrentThreadId()) return;
    auto& s = *incoming->state;
    const bool same = current && !quarantine && std::any_of(scan.matches.begin(), scan.matches.end(),
        [&](const ScreenMatch& m) {
            return m.identity == ScreenIdentity::Unique && m.screen.handle == current && m.screen.key == s.key &&
                   s.route.matches(m.screen);
        });
    InterlockedExchange64(&s.reportedTopology, same ? s.topology : 0);
    InterlockedIncrement64(&s.beat);
}

void Displays::desktopEdge(std::optional<unsigned> edge)
{
    if (!incoming || uiThread != GetCurrentThreadId()) return;
    const LONG value = edge && *edge < 4 ? LONG(1 + *edge) : 0;
    InterlockedExchange(&incoming->state->edge, stopPending() ? -value : value);
    heartbeat();
}

std::optional<unsigned> Displays::desktopEdgeFor(uint64_t key) const
{
    const auto it = running.find(key);
    if (it == running.end()) return {};
    auto& child = *it->second;
    if (!child.responsive(heartbeatClock())) return {};
    const auto edge = read(child.channel->state->edge);
    if (!edge || edge < -4 || edge > 4 || (edge < 0) != stopPending()) return {};
    return unsigned((edge < 0 ? -edge : edge) - 1);
}

bool Displays::requestHub(Hub action)
{
    if (!incoming || !connected() || read(incoming->state->detached)) return false;
    auto& v = incoming->state->hub;
    if (action == Hub::Restore) InterlockedExchange(&v, LONG(action));
    else if (InterlockedCompareExchange(&v, LONG(action), 0)) return false;
    return true;
}

std::optional<Displays::Hub> Displays::takeHub()
{
    bool tray = false;
    for (const auto& [key, child] : running) {
        if (!child->channel || child->closingAt || !child->wanted) continue;
        auto& state = *child->channel->state;
        const auto intent = InterlockedExchange(&state.hub, 0);
        if (read(state.detached) || !read(state.ready)) continue;
        if (intent == LONG(Hub::Restore)) return Hub::Restore;
        if (intent == LONG(Hub::Tray) && desktopEdgeFor(key)) tray = true;
    }
    return tray ? std::optional{Hub::Tray} : std::nullopt;
}

void Displays::acknowledge(LONG request)
{
    if (incoming && request > 0 && requested() == request)
        InterlockedExchange(&incoming->state->confirmed, request);
}

void Displays::wakeChildren()
{
    for (const auto& [_, child] : running) {
        if (!child->process || child->closingAt || WaitForSingleObject(child->process, 0) != WAIT_TIMEOUT) continue;
        if (auto panel = panelOf(GetProcessId(child->process))) wake(panel, stopForPresentation, 0, 0);
    }
}

bool Displays::requestPresentation()
{
    if (!signal || GetCurrentThreadId() != uiThread || (parent && !connected())) return false;
    latch(signal, true);
    wake(parent ? parent : input, stopForPresentation, 0, 0);
    return true;
}

void Displays::present(bool enable)
{
    if (!signal) return;
    if (parent) {
        if (enable && connected()) {
            latch(signal, false);
            wake(parent, stopForPresentation, 0, 0);
        }
        return;
    }
    if (active == enable) return;
    active = enable;
    // Exit is an intent. Only poll() can release a fully settled round.
    if (!enable) {
        InterlockedOr64(signal, exiting);
        return;
    }
    const auto word = latch(signal, true);
    round = roundOf(word);
    const auto now = GetTickCount64();
    began = now - (DWORD(now) - DWORD(word));
    wakeChildren();
}

void Displays::stop(Child& child)
{
    if (!child.process || child.closingAt) return;
    child.closingAt = GetTickCount64();
    InterlockedExchange(&child.channel->state->terminal, 1);
    if (WaitForSingleObject(child.process, 0) == WAIT_TIMEOUT)
        if (auto panel = panelOf(GetProcessId(child.process))) PostMessageW(panel, WM_CLOSE, 0, 0);
    // Keep the handle and mapping. A successor must wait for the kernel to
    // release the previous process's per-monitor mutex.
}

Displays::Report Displays::poll(bool localStopped, bool allowStart)
{
    Report report{};
    if (parent) return report;
    const auto now = GetTickCount64();
    const auto word = signal ? read(*signal) : 0;
    const bool settling = word > 0 && roundOf(word) == round;
    const auto pending = [&](const std::wstring& label, ULONGLONG joined) {
        append(report.pending, label);
        if (now >= std::max(began, joined) + i9::confirmationLimitMs) report.timeout = true;
    };
    if (active) {
        report.total = 1;
        if (localStopped) ++report.stopped;
    }
    if (settling && !localStopped) pending(L"主 Dock", 0);
    for (auto it = running.begin(); it != running.end();) {
        auto& child = *it->second;
        auto retry = [&] {
            if (child.attempts >= 4) child.gaveUp = true;
            else child.retryAt = now + (250ull << child.attempts);
        };
        if (child.process && WaitForSingleObject(child.process, 0) == WAIT_OBJECT_0) {
            DWORD exitCode{};
            const bool userExit = !child.closingAt && read(child.channel->state->ready) &&
                !read(child.channel->state->detached) &&
                GetExitCodeProcess(child.process, &exitCode) && exitCode == 0;
            child.release();
            if (userExit) child.dismissed = true;
            else if (child.wanted && !child.closingAt) retry();
            child.closingAt = 0;
        }
        if (!child.process && !child.wanted) { it = running.erase(it); continue; }
        // Don't reopen a deliberately closed Dock on an unrelated rescan
        // (unlock, F4 release, another display changing resolution).
        if (child.dismissed) { ++it; continue; }
        if (!child.process && child.wanted && !child.gaveUp && spawnAllowed && allowStart && now >= child.retryAt) {
            launch(child, it->first);
            if (!child.process) retry();
        }
        ++it;
        // A satellite can observe loss before the coordinator's next scan.
        // Its old receipt must not cover a replug while it still owns the mutex.
        const bool attached = child.attached();
        const bool ready = child.responsive(heartbeatClock());
        if (ready && now >= child.started + 15000) child.attempts = 0;
        if (child.process && !attached && !child.closingAt && now >= child.started + 12000) {
            // A slow or blocked child must really exit before retrying.
            stop(child);
            retry();
        }
        if (child.gaveUp || (child.closingAt && now >= child.closingAt + 2500) || (attached && !ready))
            append(report.unavailable, child.label);
        if (ready) ++report.ready;
        if (!settling) continue;
        // A current stop receipt certifies disposal, not an interactive UI.
        const bool confirmed = attached && read(child.channel->state->confirmed) == round;
        if (active) {
            ++report.total;
            if (confirmed) ++report.stopped;
        }
        if (!confirmed) pending(child.label, child.joined);
    }
    if (settling && !active && (word & exiting) && report.pending.empty() &&
        InterlockedCompareExchange64(signal, word | released, word) == word) wakeChildren();
    return report;
}

std::wstring Displays::Report::text() const
{
    if (!total && !pending.empty())
        return (timeout ? L"退出演示 · 停采超时未确认 " : L"退出演示 · 等待停采 ") + pending;
    if (!total) return unavailable.empty() ? L"" : L"副屏暂不可用 · " + unavailable;
    auto text = L"演示 · 已停采 " + std::to_wstring(stopped) + L"/" + std::to_wstring(total);
    if (!pending.empty()) text += (timeout ? L" · 超时未确认 " : L" · 等待 ") + pending;
    return text;
}

Displays::~Displays()
{
    for (auto& [_, child] : running) stop(*child);
    if (!parent && input && generation && UINT_PTR(GetPropW(input, group)) == generation)
        RemovePropW(input, group);
    if (instance) CloseHandle(instance);
    if (ownerProcess) CloseHandle(ownerProcess);
    if (signal) UnmapViewOfFile(const_cast<LONG64*>(signal));
    if (stopMapping) CloseHandle(stopMapping);
}
} // namespace vitra::dock

extern "C" int32_t __cdecl vg_prepare_displays(void)
{
    try {
        if (!vitra::dock::verifiedOwner()) return -1;
        return vitra::dock::profiles::prepare(vitra::dock::connectedDisplays());
    } catch (...) { return -1; }
}
