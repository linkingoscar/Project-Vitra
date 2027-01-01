// Candidate rules adapted from Lumedesktop 1883ecf, dock_target_repair.cpp
// (Replacement, ParseRelease, Upgrade, RegisteredLocation, DockShortcutCache).
// AGPL-3.0-only, see third-party/licenses/Lumedesktop.txt.
#pragma once

#include "../app_index.h"
#include "../identity.h"

#include <array>
#include <span>

namespace vitra::dock::repair {

enum class Status { Intact, Review, Invalid, Ambiguous, Denied, Incomplete };
enum class Evidence { CurrentShortcut, CachedShortcut, VersionDirectory, UserAppPath, MachineAppPath };
enum class Coverage { Complete, Truncated, TimedOut, Denied, Failed, Cancelled };

struct Changes {
    bool source, target, args, workdir, model;
};

struct Candidate {
    Launch binding;
    Evidence evidence;
    Changes changed;
};

// A value snapshot for display only. Even Review requires a fresh confirmation
// and re-resolution by the owner of the pin. Never log or persist this report.
struct Report {
    Launch original;
    Status status{Status::Invalid};
    std::vector<Candidate> candidates;
    Coverage coverage{Coverage::Complete};
};

// Already verified Launch snapshots, not raw AppEntry rows or window IDs.
// Default to incomplete when no catalog was supplied for a missing link.
struct CatalogView {
    std::span<const Launch> entries{};
    Coverage coverage{Coverage::Failed};
};

struct VerifiedCatalog {
    std::vector<Launch> entries;
    Coverage coverage{Coverage::Failed};
};

// On-demand COM worker only. Complete covers eligible .lnk files in both
// Programs trees with the original link filename or the EXE stem + .lnk.
// Depth 8, 8192 directory records, 2048 links, 64 parses, 450 ms cooperative.
// No AppsFolder conversion, arbitrary renamed links, Desktop or disk search.
VerifiedCatalog verifiedLinks(const Launch& original, const std::atomic<bool>& cancel);

namespace detail {
namespace fs = std::filesystem;
using identity::same;
using Text = std::wstring_view;

VerifiedCatalog verifiedPrograms(const Launch& original, const std::atomic<bool>& cancel,
                                 const dock::detail::ProgramRoots& roots, ULONGLONG deadline);

inline Changes changes(const Launch& a, const Launch& b)
{
    return {a.source != b.source, a.target != b.target, a.args != b.args,
            a.workdir != b.workdir, a.model != b.model};
}

inline bool unsafeHost(const std::wstring& target)
{
    if (identity::sharedHost(target)) return true;
    const auto stem = fs::path(target).stem().native();
    for (auto name : {L"update", L"updater", L"setup", L"uninstall", L"cmd", L"powershell",
                      L"pwsh", L"chrome", L"msedge", L"firefox", L"brave"})
        if (same(stem, name)) return true;
    return false;
}

inline bool absolute(Text path)
{
    if (path.size() < 4 || path.size() >= 1024 || path[1] != L':' || path[2] != L'\\' ||
        !((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) ||
        path.find_first_of(L":/*?\"<>|\r\n", 2) != Text::npos || path.find(L'\0') != Text::npos)
        return false;
    for (size_t i = 3; i < path.size(); ++i) {
        if (path[i] == L'\\' && (path[i-1] == L'\\' || path[i-1] == L'.' || path[i-1] == L' ')) return false;
    }
    return path.back() != L'\\' && path.back() != L'.' && path.back() != L' ';
}

inline void offer(Report& out, const Launch& item, Evidence evidence)
{
    for (const auto& prior : out.candidates) {
        if (prior.binding.source == item.source && sameLaunch(prior.binding, item) &&
            prior.binding.model == item.model) return;
    }
    if (out.candidates.size() == 64) {
        // Preserve an earlier access failure or timeout. The display cap
        // must not change which recovery action the owner offers.
        if (out.coverage == Coverage::Complete) out.coverage = Coverage::Truncated;
        return;
    }
    out.candidates.push_back({item, evidence, changes(out.original, item)});
}

inline void finish(Report& out)
{
    if (out.coverage == Coverage::Denied) out.status = Status::Denied;
    else if (out.coverage != Coverage::Complete) out.status = Status::Incomplete;
    else if (out.candidates.empty()) out.status = Status::Invalid;
    else if (out.candidates.size() != 1 || unsafeHost(out.original.target) ||
             unsafeHost(out.candidates.front().binding.target)) out.status = Status::Ambiguous;
    else out.status = Status::Review;
}

inline bool relatedLink(const Launch& pin, const Launch& item)
{
    return absolute(item.source) && !same(item.source, pin.source) &&
           same(fs::path(item.source).extension().native(), L".lnk") &&
           same(item.target, pin.target) && (pin.model.empty() || same(pin.model, item.model));
}

// The approved pin itself is the last known link identity. Unpinning forgets
// it without a second cache. Never turn a desktop AUMID into an AppsFolder URI.
inline Report missingLink(const Launch& pin, CatalogView links)
{
    Report out{pin};
    if (!absolute(pin.source) || !same(fs::path(pin.source).extension().native(), L".lnk") ||
        !absolute(pin.target) || !same(fs::path(pin.target).extension().native(), L".exe")) return out;
    out.coverage = links.coverage;
    if (links.entries.size() > 4096 && out.coverage == Coverage::Complete) out.coverage = Coverage::Truncated;
    for (const auto& item : links.entries.first(std::min<size_t>(4096, links.entries.size()))) {
        if (!relatedLink(pin, item)) continue;
        offer(out, item, Evidence::CachedShortcut);
    }
    finish(out);
    return out;
}

struct Release {
    std::wstring prefix;
    std::array<unsigned, 4> number{};
};

inline std::optional<Release> release(Text name)
{
    const auto start = name.find_first_of(L"0123456789");
    if (start == Text::npos) return {};
    Release result{std::wstring(name.substr(0, start))};
    if (start && !same(result.prefix, L"app-") && !same(result.prefix, L"v")) return {};
    size_t field = 0;
    for (size_t i = start;;) {
        const size_t begin = i;
        if (field == result.number.size()) return {};
        while (i < name.size() && name[i] >= L'0' && name[i] <= L'9') {
            if (i - begin >= 9) return {};
            result.number[field] = result.number[field] * 10 + unsigned(name[i++] - L'0');
        }
        if (i == begin) return {};
        ++field;
        if (i == name.size()) break;
        if (name[i++] != L'.') return {};
    }
    if (field < 2) return {};
    return result;
}

inline bool appPathMatches(const fs::path& old, const fs::path& file)
{
    auto product = old.parent_path();
    if (same(product.filename().native(), L"bin") || same(product.filename().native(), L"Application"))
        product = product.parent_path();
    if (old.stem().native().size() < 3 || !same(product.filename().native(), old.stem().native())) return false;
    const auto suffix = old.lexically_relative(product.parent_path());
    auto base = file;
    for (auto it = suffix.begin(); it != suffix.end(); ++it) base = base.parent_path();
    return absolute(file.native()) && same((base / suffix).native(), file.native());
}

inline bool missing(DWORD code)
{
    return code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND;
}

inline void failure(Report& out, DWORD code)
{
    if (code == ERROR_ACCESS_DENIED || code == ERROR_PRIVILEGE_NOT_HELD) out.coverage = Coverage::Denied;
    else if (out.coverage == Coverage::Complete) out.coverage = Coverage::Failed;
}

// resolveLaunch does not promise a last error. Distinguish inability to
// read the file from a failed parse without assuming the source is missing.
inline DWORD readAccess(const fs::path& path)
{
    const auto file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE |
                                  FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) return GetLastError();
    CloseHandle(file);
    return ERROR_SUCCESS;
}

// Check the parents in order before probing a missing pin or scanning siblings.
// Do not follow reparse points or reach into a redirected/network directory.
inline DWORD probe(const fs::path& file, bool directory)
{
    if (!absolute(file.native()) || GetDriveTypeW(file.root_path().c_str()) != DRIVE_FIXED) return ERROR_INVALID_NAME;
    auto current = file.root_path();
    for (const auto& part : file.relative_path()) {
        current /= part;
        const DWORD attrs = GetFileAttributesW(current.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) return GetLastError();
        if (attrs & (FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_REPARSE_POINT |
                     FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS) ||
            bool(attrs & FILE_ATTRIBUTE_DIRECTORY) != (current != file || directory)) return ERROR_INVALID_NAME;
    }
    return ERROR_SUCCESS;
}

inline std::optional<Launch> installed(Report& out, const fs::path& path)
{
    const auto code = probe(path, false);
    if (code != ERROR_SUCCESS) {
        if (!missing(code) && code != ERROR_INVALID_NAME) failure(out, code);
        return {};
    }
    DWORD type{};
    if (!GetBinaryTypeW(path.c_str(), &type)) {
        const auto error = GetLastError();
        if (error != ERROR_BAD_EXE_FORMAT) failure(out, error);
        return {};
    }
    if (type != SCS_32BIT_BINARY && type != SCS_64BIT_BINARY) return {};
    return resolveLaunch(path.native());
}

inline void upgrades(Report& out, const fs::path& dir, const Release& previous)
{
    const auto root = dir.parent_path();
    if (root == root.root_path()) return;
    for (auto name : {L"Desktop", L"Downloads", L"Documents", L"Temp", L"Programs", L"Program Files",
                      L"Program Files (x86)", L"Windows", L"System32", L"Users", L"Local", L"Roaming",
                      L"Apps", L"Tools", L"WindowsApps"})
        if (same(root.filename().native(), name)) return;
    const auto code = probe(root, true);
    if (code != ERROR_SUCCESS) {
        if (!missing(code)) failure(out, code);
        return;
    }
    auto newest = previous.number;
    const auto suffix = fs::path(out.original.source).lexically_relative(dir);
    std::error_code ec;
    size_t scanned{};
    const auto deadline = GetTickCount64() + 450;
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        if (++scanned > 512 || GetTickCount64() >= deadline) {
            if (out.coverage == Coverage::Complete)
                out.coverage = scanned > 512 ? Coverage::Truncated : Coverage::TimedOut;
            break;
        }
        const auto next = release(it->path().filename().native());
        if (!next || !same(next->prefix, previous.prefix) || next->number <= previous.number ||
            next->number < newest) continue;
        if (const auto app = installed(out, it->path() / suffix)) {
            if (next->number > newest) out.candidates.clear();
            newest = next->number;
            offer(out, *app, Evidence::VersionDirectory);
        }
    }
    if (ec) failure(out, DWORD(ec.value()));
    if (GetTickCount64() >= deadline && out.coverage == Coverage::Complete) out.coverage = Coverage::TimedOut;
}

inline void appPaths(Report& out, const fs::path& old)
{
    if (!appPathMatches(old, old)) return;
    const auto key = L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\" + old.filename().native();
    for (auto hive : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
        wchar_t value[1026]{};
        DWORD bytes = sizeof(value);
        const auto error = RegGetValueW(hive, key.c_str(), nullptr, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ |
                                        RRF_NOEXPAND, nullptr, value, &bytes);
        if (missing(error)) continue;
        if (error != ERROR_SUCCESS || bytes < sizeof(wchar_t) || bytes % sizeof(wchar_t)) {
            failure(out, error);
            continue;
        }
        std::wstring raw(value, bytes / sizeof(wchar_t) - 1);
        if (raw.size() >= 2 && raw.front() == L'"' && raw.back() == L'"') raw = raw.substr(1, raw.size()-2);
        if (!appPathMatches(old, raw)) continue;
        if (auto app = installed(out, raw))
            offer(out, *app, hive == HKEY_CURRENT_USER ? Evidence::UserAppPath : Evidence::MachineAppPath);
    }
}

inline Report current(const Launch& pin, const Launch& fresh)
{
    Report out{pin};
    if (pin.source != fresh.source) return out;
    if (sameLaunch(pin, fresh) && pin.model == fresh.model) out.status = Status::Intact;
    else if (!pin.target.empty() && !fresh.target.empty() && same(fs::path(pin.source).extension().native(), L".lnk")) {
        offer(out, fresh, Evidence::CurrentShortcut);
        finish(out);
    }
    return out;
}
} // namespace detail

// Run on a COM worker. Never resolve an unselected Start menu tree. For
// packages, packagedLaunch checks both actual registration and the full ID.
inline Report inspect(const Launch& pin, CatalogView links = {})
{
    namespace fs = std::filesystem;
    Report out{pin};
    if (pin.target.empty()) {
        if (pin.model.empty() || pin.source != L"shell:AppsFolder\\" + pin.model ||
            !pin.args.empty() || !pin.workdir.empty()) return out;
        if (auto app = packagedLaunch(pin.source)) return detail::current(pin, *app);
        return out;
    }
    const fs::path source(pin.source);
    const bool link = identity::same(source.extension().native(), L".lnk");
    if (!link && (!identity::same(source.extension().native(), L".exe") ||
                  !identity::same(pin.source, pin.target))) return out;
    const auto code = detail::probe(source, false);
    if (code == ERROR_SUCCESS) {
        if (auto app = resolveLaunch(pin.source)) {
            if (!link) app->model = pin.model; // Same path-scoped hint as validLaunch.
            return detail::current(pin, *app);
        }
        if (const auto error = detail::readAccess(source)) detail::failure(out, error);
    } else if (detail::missing(code)) {
        if (link) out = detail::missingLink(pin, links);
        else if (!detail::unsafeHost(pin.target)) {
            // WindowsApps is package-managed. Never enumerate or guess its contents.
            for (const auto& part : source)
                if (identity::same(part.native(), L"WindowsApps")) return out;
            auto dir = source.parent_path();
            bool versioned = false;
            for (int depth = 0; depth < 3 && dir != source.root_path(); ++depth, dir = dir.parent_path()) {
                if (const auto previous = detail::release(dir.filename().native())) {
                    versioned = true;
                    detail::upgrades(out, dir, *previous);
                    break;
                }
            }
            if (!versioned) detail::appPaths(out, source);
        }
        const auto recheck = detail::probe(source, false);
        if (!detail::missing(recheck)) {
            out.candidates.clear();
            detail::failure(out, recheck); // Source changed while collecting.
        }
    } else if (code != ERROR_INVALID_NAME) detail::failure(out, code);
    detail::finish(out);
    return out;
}

} // namespace vitra::dock::repair
