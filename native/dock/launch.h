#pragma once

#include <windows.h>
#include <optional>
#include <string>

namespace vitra::dock {

// A user-selected local program or a snapshot of a shortcut. Window titles
// and relaunch commands supplied by running processes are never used here.
struct Launch {
    std::wstring label, source, target, args, workdir, model;
};

// Normalize and validate a non-root folder before indexing it.
bool localProgramFolder(std::wstring& path);

// Shortcut reads require COM on the calling thread.
std::optional<Launch> resolveLaunch(const std::wstring& source);
bool sameLaunch(const Launch& a, const Launch& b);
bool validLaunch(const Launch& launch);
bool startLaunch(const Launch& launch, DWORD* processId = nullptr, FILETIME* created = nullptr);

} // namespace vitra::dock
