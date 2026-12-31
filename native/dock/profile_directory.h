#pragma once
#include <windows.h>
#include <shellapi.h>
#include <cstdint>
#include <filesystem>
#include <string_view>
#include "vitra_glass.h"

namespace vitra::dock {
struct DisplaySelector {
    uint64_t key{};
    UINT_PTR owner{}, group{}, channel{};
    bool valid{true};
};

inline DisplaySelector parseDisplaySelector(int count, LPWSTR* args)
{
    DisplaySelector s;
    for (int i = 1; i < count; ++i) {
        std::wstring_view arg(args[i]);
        const auto take = [&](uint64_t& value, size_t prefix, bool hex = false) {
            auto part = arg.substr(prefix);
            if (value || part.empty() || (hex ? part.size() != 16 : part.size() > 20) ||
                part.find_first_not_of(hex ? L"0123456789abcdef" : L"0123456789") != part.npos) {
                s.valid = false;
            } else {
                value = wcstoull(part.data(), nullptr, hex ? 16 : 10);
                if (!value) s.valid = false;
            }
        };
        if (arg.starts_with(L"--display=")) take(s.key, 10, true);
        else if (arg.starts_with(L"--owner=")) take(s.owner, 8);
        else if (arg.starts_with(L"--group=")) take(s.group, 8);
        else if (arg.starts_with(L"--channel=")) take(s.channel, 10);
        else if (arg == L"--display") s.valid = false;
    }
    if (s.key ? (!s.owner || !s.group || !s.channel) : (s.owner || s.group || s.channel)) s.valid = false;
    return s;
}

inline const DisplaySelector& displaySelector()
{
    static const auto selector = [] {
        int count{};
        auto args = CommandLineToArgvW(GetCommandLineW(), &count);
        if (!args) return DisplaySelector{.valid = false};
        const auto result = parseDisplaySelector(count, args);
        if (args) LocalFree(args);
        return result;
    }();
    return selector;
}

inline uint64_t displayKey() { return displaySelector().key; }

inline bool localDirectory(const std::filesystem::path& dir)
{
    if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
    const auto attr = GetFileAttributesW(dir.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) &&
           !(attr & FILE_ATTRIBUTE_REPARSE_POINT);
}

// Inspect only. No directory may be created before the screen preflight.
inline std::filesystem::path profileRoot()
{
    wchar_t local[32768]{};
    auto n = GetEnvironmentVariableW(L"LOCALAPPDATA", local, ARRAYSIZE(local));
    if (!n || n >= ARRAYSIZE(local) || n < 3 || local[1] != L':' || local[2] != L'\\') return {};
    std::filesystem::path dir(local);
    if (GetDriveTypeW(dir.root_path().c_str()) != DRIVE_FIXED) return {};
    dir /= L"Vitra";
    return dir;
}

inline std::filesystem::path profileDirectory()
{
    uint64_t key{};
    if (vg_profile_scope(&key) < 0) return {};
    auto dir = profileRoot();
    if (dir.empty()) return {};
    if (!localDirectory(dir)) return {};
    if (key) {
        wchar_t name[32]{};
        swprintf_s(name, L"display-%016llx", key);
        dir /= name;
        if (!localDirectory(dir)) return {};
    }
    return dir;
}
} // namespace vitra::dock
