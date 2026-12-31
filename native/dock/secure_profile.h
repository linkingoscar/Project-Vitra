#pragma once

// Shared by the launcher and the icon overrides. Only ciphertext crosses
// the Rust writer boundary, and each store has its own compare-and-swap key.
#include "vitra_preferences.h"
#include "vitra_glass.h"
#include <windows.h>
#include <wincrypt.h>
#include <dpapi.h>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace vitra::preferences {

inline constexpr DWORD maxBytes = 96 * 1024;
struct Buffer {
    DATA_BLOB data{};
    Buffer() = default;
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
    ~Buffer()
    {
        if (data.pbData) {
            SecureZeroMemory(data.pbData, data.cbData);
            LocalFree(data.pbData);
        }
    }
};

inline bool sealAndReplace(uint32_t kind, std::wstring& plain, std::vector<uint8_t>& revision)
{
    if (plain.empty() || plain.size() > maxBytes / sizeof(wchar_t)) return false;
    DATA_BLOB input{DWORD(plain.size() * sizeof(wchar_t)), reinterpret_cast<BYTE*>(plain.data())};
    Buffer sealed;
    const auto ok = CryptProtectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &sealed.data);
    SecureZeroMemory(input.pbData, input.cbData);
    if (!ok || !sealed.data.cbData || sealed.data.cbData > maxBytes) return false;
    std::vector<uint8_t> bytes(sealed.data.pbData, sealed.data.pbData + sealed.data.cbData);
    if (!replace(kind, revision, bytes)) return false;
    revision.swap(bytes);
    return true;
}

// A missing profile is an empty revision. A damaged or unreadable existing
// profile must not be treated as a blank one and silently overwritten.
inline bool openSealed(const std::filesystem::path& path, Buffer& clear, std::vector<uint8_t>& revision)
{
    // Launcher panels may outlive the permission to read their cached path.
    uint64_t key{};
    if (vg_profile_scope(&key) < 0) return false;
    const auto file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                  FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        const auto error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
    }
    std::vector<BYTE> bytes(maxBytes + 1);
    DWORD length{};
    BY_HANDLE_FILE_INFORMATION info{};
    const bool read = GetFileInformationByHandle(file, &info) &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
        ReadFile(file, bytes.data(), DWORD(bytes.size()), &length, nullptr);
    CloseHandle(file);
    if (!read || !length || length > maxBytes) return false;
    DATA_BLOB input{length, bytes.data()};
    if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &clear.data) ||
        !clear.data.cbData || clear.data.cbData % sizeof(wchar_t) || clear.data.cbData > maxBytes) return false;
    uint64_t current{};
    if (vg_profile_scope(&current) < 0 || current != key) return false;
    bytes.resize(length);
    revision.swap(bytes);
    return true;
}
} // namespace vitra::preferences
