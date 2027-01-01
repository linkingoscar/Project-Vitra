#include "display_profile.h"
#include "display_probe.h"
#include "profile_directory.h"
#include "vitra_preferences.h"
#include <algorithm>
#include <atomic>
#include <cstring>

namespace vitra::dock {
namespace {
using profiles::Map;
using profiles::Link;
constexpr uint64_t signature = 0x31534b4e494c4756ull; // VGLINKS1, little endian
constexpr size_t maxScreens = 256;
constexpr size_t row = 3 * sizeof(uint64_t);

// The snapshot passed to the Rust writer is immutable. A concurrent renderer
// reply must see either the whole previous version or the whole new version.
struct Scope {
    Map map;
    std::optional<uint64_t> storage;
    bool allowed{};
};
std::atomic<std::shared_ptr<const Scope>> scope;

bool missing()
{
    const auto error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

std::optional<Map> load()
{
    const auto root = profileRoot();
    if (root.empty()) return {};
    const auto attr = GetFileAttributesW(root.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) return missing() ? std::optional<Map>(Map{}) : std::nullopt;
    if (!(attr & FILE_ATTRIBUTE_DIRECTORY) || (attr & FILE_ATTRIBUTE_REPARSE_POINT)) return {};
    for (const bool legacy : {false, true}) {
        const auto file = root / (legacy ? L"displays.v1" : L"display-links.v1");
        HANDLE handle = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            if (missing()) continue;
            return {};
        }
        struct Close { HANDLE value; ~Close() { CloseHandle(value); } } close{handle};
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(handle, &info) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            info.nFileSizeHigh || !info.nFileSizeLow || info.nFileSizeLow > (maxScreens + 1) * row)
            return {};
        std::vector<uint8_t> bytes(info.nFileSizeLow);
        DWORD n{};
        if (!ReadFile(handle, bytes.data(), info.nFileSizeLow, &n, nullptr) || n != info.nFileSizeLow) return {};
        if (!legacy) return Map::decode(bytes);
        Map map;
        if (bytes.size() != sizeof(map.home)) return {};
        std::memcpy(&map.home, bytes.data(), sizeof(map.home));
        if (!map.home) return {};
        return map;
    }
    return Map{};
}

DWORD modelOf(const Screen& screen)
{
    return screen.paths.size() == 1 ? screen.paths.front().model : 0;
}

std::wstring hex(uint64_t key)
{
    wchar_t name[17]{};
    swprintf_s(name, L"%016llx", key);
    return name;
}

bool sameScreen(const Screen& a, const Screen& b)
{
    if (a.key != b.key || a.handle != b.handle || a.primary != b.primary ||
        a.incomplete != b.incomplete || a.paths.size() != b.paths.size()) return false;
    return std::equal(a.paths.begin(), a.paths.end(), b.paths.begin(),
        [](const DisplayPath& x, const DisplayPath& y) {
            return x.adapter.LowPart == y.adapter.LowPart && x.adapter.HighPart == y.adapter.HighPart &&
                   x.target == y.target && x.interfaceKey == y.interfaceKey && x.model == y.model;
        });
}
} // namespace

std::vector<uint8_t> profiles::Map::encode() const
{
    if (!version || links.size() > maxScreens) return {};
    std::vector<uint64_t> words{signature, version, home};
    for (const auto& link : links) words.insert(words.end(), {link.key, link.model, link.profile});
    const auto* first = reinterpret_cast<const uint8_t*>(words.data());
    return {first, first + words.size() * sizeof(uint64_t)};
}

std::optional<Map> profiles::Map::decode(std::span<const uint8_t> bytes)
{
    if (bytes.empty() || bytes.size() > (maxScreens + 1) * row || bytes.size() % row) return {};
    std::vector<uint64_t> words(bytes.size() / sizeof(uint64_t));
    std::memcpy(words.data(), bytes.data(), bytes.size());
    if (words[0] != signature || !words[1]) return {};
    Map result{words[1], words[2]};
    for (size_t i = 3; i < words.size(); i += 3) {
        Link item{words[i], words[i + 1], words[i + 2]};
        if (!item.key || item.model > MAXDWORD || !item.profile ||
            std::any_of(result.links.begin(), result.links.end(), [&](const Link& prior) {
                return prior.key == item.key || prior.profile == item.profile;
            })) return {};
        result.links.push_back(item);
    }
    if (result.home && std::none_of(result.links.begin(), result.links.end(),
        [&](const Link& link) { return link.key == result.home; })) return {};
    return result;
}

DisplayTopology profiles::Map::classify(uint64_t revision, std::vector<Screen> screens) const
{
    std::vector<Screen> history;
    if (home) {
        for (const auto& link : links) {
            Screen old;
            old.key = link.key;
            // A port number cannot survive a reboot as historical evidence.
            old.paths.push_back({{}, UINT_MAX, link.key, DWORD(link.model)});
            history.push_back(std::move(old));
        }
    }
    auto result = identifyDisplays(revision, std::move(screens), history);
    for (auto& match : result.matches) {
        // A previous interface coming back after its profile was explicitly
        // relocated must not get a second writer for the same directory.
        if (match.identity != ScreenIdentity::Unique || !home) continue;
        for (const auto& old : links)
            if (old.profile == match.screen.key && old.key != match.screen.key) {
                match.identity = ScreenIdentity::Rebind;
                match.candidates.push_back(old.key);
            }
    }
    return result;
}

std::optional<uint64_t> profiles::Map::select(const DisplayTopology& scan, uint64_t satellite) const
{
    if (satellite && (!home || satellite == home || !scan.resolve(0, home))) return {};
    const auto monitor = scan.resolve(home, satellite);
    if (!monitor) return {};
    for (const auto& m : scan.matches) {
        if (m.screen.handle != monitor || m.identity != ScreenIdentity::Unique) continue;
        // Offline fallback changes the presentation surface only. It never
        // acquires the old main's profile or an unrelated satellite profile.
        if (!satellite) {
            if (home && m.screen.key != home) return {};
            return uint64_t{};
        }
        for (const auto& link : links)
            if (link.key == satellite) return link.profile;
        return satellite;
    }
    return {};
}

bool profiles::Map::save(Map next)
{
    next.version = version + 1;
    const auto bytes = next.encode();
    if (bytes.empty() || decode(bytes) != next || load() != *this) return false;
    // The Rust writer compares the entire old map under the same lock as
    // every pending preference commit. Never replace the E12 fallback file.
    if (!preferences::replace(VG_DISPLAY_LINKS, encode(), bytes)) return false;
    *this = std::move(next);
    return true;
}

int profiles::prepare(std::vector<Screen> screens)
{
    if (const auto source = scriptedDisplays()) screens = source();
    const auto map = load();
    const auto satellite = displayKey();
    auto start = std::make_shared<Scope>();
    if (map) {
        start->map = *map;
        start->storage = map->select(map->classify(1, std::move(screens)), satellite);
    }
    const bool available = start->storage.has_value();
    start->allowed = available;
    scope.store(std::move(start));
    return available ? 1 : satellite ? -1 : 0;
}

std::unique_ptr<Displays::Profile> Displays::Profile::startup()
{
    auto result = std::make_unique<Profile>();
    if (const auto saved = scope.load()) {
        result->managed = true;
        result->links = saved->map;
        result->attached = saved->storage.has_value();
        result->valid = load() == saved->map;
    }
    return result;
}

void Displays::route()
{
    const auto before = quarantine;
    const auto found = std::find_if(scan.matches.begin(), scan.matches.end(),
        [&](const ScreenMatch& item) { return current && current == item.screen.handle; });
    const bool changed = found == scan.matches.end() ? profile->previous.has_value() :
        !profile->previous || !sameScreen(found->screen, *profile->previous);
    if (found == scan.matches.end()) profile->previous.reset();
    else profile->previous = found->screen;
    if (changed || !routeEpoch) ++routeEpoch;
    if (!profile->managed) return;
    profile->valid = load() == profile->links;
    auto old = scope.load();
    const auto selected = profile->links.select(scan, displayKey());
    const bool available = profile->valid && profile->attached && selected && selected == old->storage;
    quarantine = !available;
    if (before != quarantine && !changed) ++routeEpoch;
    if (old->allowed != available || old->map != profile->links)
        scope.store(std::make_shared<Scope>(Scope{profile->links, old->storage, available}));
}

bool Displays::setHome(uint64_t next)
{
    if (!profile->managed || quarantine || !profile->valid) return false;
    Map map = profile->links;
    map.home = next;
    if (next) {
        const auto candidate = map.classify(scan.revision + 1, enumerate());
        if (!candidate.resolve(0, next)) return false;
        for (const auto& m : candidate.matches) {
            if (m.identity != ScreenIdentity::Unique) continue;
            if (std::none_of(map.links.begin(), map.links.end(),
                    [&](const Link& l) { return l.key == m.screen.key; }))
                map.links.push_back({m.screen.key, modelOf(m.screen), m.screen.key});
        }
    }
    return profile->links.save(std::move(map));
}

std::optional<Displays::Binding> Displays::rebinding(size_t option) const
{
    if (parent || !profile->managed || !profile->valid || !home || active) return {};
    const auto& map = profile->links;
    const auto now = identifyDisplays(scan.revision, enumerate());
    if (now.matches.size() != scan.matches.size()) return {};
    std::vector<Binding> choices;
    const bool lostHome = !now.resolve(0, home);
    for (const auto& raw : now.matches) {
        const auto& s = raw.screen;
        const auto it = std::find_if(scan.matches.begin(), scan.matches.end(),
            [&](const ScreenMatch& m) { return sameScreen(m.screen, s); });
        if (it == scan.matches.end()) return {};
        if (raw.identity != ScreenIdentity::Unique) continue;
        const bool primary = s.key == home || (s.primary && lostHome);
        if (!(primary && lostHome) && it->identity != ScreenIdentity::Rebind) continue;
        const auto add = [&](uint64_t from, uint64_t folder) {
            auto prompt = std::wstring(primary ? L"主 Dock" : L"副屏 Dock") +
                L" · " + (from ? L"原屏幕 " + hex(from) : L"独立配置 " + hex(folder)) +
                L"\n新屏幕 " + s.label + L" · " + hex(s.key) +
                L"\n\n确认后此屏将使用" + (primary ? L"主配置" : L"display-" + hex(folder)) +
                L"中的固定项、外观、启动台和托盘。不会复制或删除旧档，采集授权不会转移。请重启 Dock 后按 F5 重新授权。";
            choices.push_back({choices.size(), 0, scan.revision, map.version, from, s.key, folder,
                               modelOf(s), std::move(prompt)});
        };
        if (primary) {
            add(home, s.key);
            continue;
        }
        if (lostHome) continue;
        for (const auto& old : map.links) {
            if (old.key == home || (old.key != s.key && now.resolve(0, old.key))) continue;
            if (std::find(it->candidates.begin(), it->candidates.end(), old.key) != it->candidates.end())
                add(old.key, old.profile);
        }
        if (std::none_of(map.links.begin(), map.links.end(), [&](const Link& link) {
                return link.key == s.key || link.profile == s.key;
            })) add(0, s.key);
    }
    if (option >= choices.size()) return {};
    choices[option].count = choices.size();
    return choices[option];
}

bool Displays::commitBinding(const Binding& request)
{
    const auto currentOption = rebinding(request.option);
    if (!currentOption || request.revision != scan.revision ||
        request.version != currentOption->version || request.count != currentOption->count ||
        request.from != currentOption->from || request.to != currentOption->to ||
        request.profile != currentOption->profile || request.model != currentOption->model) return false;
    auto next = profile->links;
    if (request.from == next.home) next.home = request.to;
    std::erase_if(next.links, [&](const Link& link) {
        return link.key == request.from || link.key == request.to;
    });
    next.links.push_back({request.to, request.model, request.profile});
    if (!profile->links.save(std::move(next))) return false;
    profile->attached = false; // No live layout reload or old grants after a rebind.
    home = profile->links.home;
    refresh(false);
    return true;
}

int profileScope(uint64_t* key)
{
    if (!key) return -1;
    if (const auto current = scope.load()) {
        if (!current->allowed || !current->storage || load() != current->map) return -1;
        *key = *current->storage;
        return 1;
    }
    *key = displayKey();
    return 0;
}
} // namespace vitra::dock

extern "C" int32_t __cdecl vg_profile_scope(uint64_t* key)
{
    try { return vitra::dock::profileScope(key); }
    catch (...) { return -1; }
}
