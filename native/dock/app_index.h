#pragma once

#include "icon_image.h"
#include "launch.h"

#include <atomic>
#include <optional>
#include <string>
#include <vector>

namespace vitra::dock {

struct AppEntry {
    std::wstring label, source;
};

struct IndexSnapshot {
    std::vector<AppEntry> entries;
    bool complete{}; // partial results are for search only, never removal or layout writes
};

struct FolderItems {
    std::vector<AppEntry> folders, files;
    bool truncated{};
};

// A stack is a single explicit directory, never a recursive drive index.
std::optional<FolderItems> folderEntries(std::wstring directory);

// The index supplies display names and candidates only. Revalidate the selected
// item for pinning and again on activation. All calls require COM on the caller.
IndexSnapshot indexSnapshot(const std::atomic<bool>& stopping);
std::vector<AppEntry> indexApps(const std::atomic<bool>& stopping);
std::optional<Launch> packagedLaunch(const std::wstring& source);
bool startPackaged(const Launch& app, const LaunchApproval& approve = {});
atrium::IconImage fileIcon(const std::wstring& source, int pixels);

namespace detail {
// Separate traversal lets the Windows test use its own private Programs tree.
struct ProgramRoots {
    std::vector<std::wstring> paths;
    DWORD error{}; // failure discovering either known folder
};
IndexSnapshot programSnapshot(const ProgramRoots& roots, const std::atomic<bool>& stopping, ULONGLONG deadline);
std::vector<AppEntry> indexPrograms(const std::vector<std::wstring>& roots, const std::atomic<bool>& stopping);
}

} // namespace vitra::dock
