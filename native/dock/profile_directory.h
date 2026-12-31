#pragma once
#include <windows.h>
#include <shellapi.h>
#include <cstdint>
#include <filesystem>
#include <string_view>

namespace vitra::dock {
inline uint64_t displayKey()
{
    static const auto key = []() -> uint64_t {
        int count{};
        auto args = CommandLineToArgvW(GetCommandLineW(), &count);
        uint64_t result{};
        for (int i = 1; args && i < count; ++i) {
            std::wstring_view arg(args[i]);
            if (!arg.starts_with(L"--display=") || arg.size() != 26) continue;
            arg.remove_prefix(10);
            if (arg.find_first_not_of(L"0123456789abcdef") == arg.npos)
                result = wcstoull(arg.data(), nullptr, 16);
        }
        if (args) LocalFree(args);
        return result;
    }();
    return key;
}

inline bool localDirectory(const std::filesystem::path& dir)
{
    if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
    const auto attr = GetFileAttributesW(dir.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) &&
           !(attr & FILE_ATTRIBUTE_REPARSE_POINT);
}

inline std::filesystem::path profileDirectory()
{
    wchar_t local[32768]{};
    auto n = GetEnvironmentVariableW(L"LOCALAPPDATA", local, ARRAYSIZE(local));
    if (!n || n >= ARRAYSIZE(local) || n < 3 || local[1] != L':' || local[2] != L'\\') return {};
    std::filesystem::path dir(local);
    if (GetDriveTypeW(dir.root_path().c_str()) != DRIVE_FIXED) return {};
    dir /= L"Vitra";
    if (!localDirectory(dir)) return {};
    if (const auto key = displayKey()) {
        wchar_t name[32]{};
        swprintf_s(name, L"display-%016llx", key);
        dir /= name;
        if (!localDirectory(dir)) return {};
    }
    return dir;
}
} // namespace vitra::dock
