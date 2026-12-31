#pragma once

#include <windows.h>
#include <wincrypt.h>
#include <dpapi.h>
#include <stdexcept>
#include <string>

namespace dock_fixture {
// Match vitra-app's encrypted, NUL-delimited VITRA2 records. The controller
// and its synthetic child share only a private user-scoped fixture directory.
inline std::string profileData(std::string record, bool encrypt = true)
{
    const std::string magic("VITRA2\0", 7);
    if (!encrypt) {
        if (!record.starts_with(magic)) throw std::runtime_error("missing protected profile");
        record.erase(0, magic.size());
    }
    BYTE purpose[] = "Vitra:Dock:2";
    DATA_BLOB entropy{sizeof(purpose) - 1, purpose};
    DATA_BLOB data{static_cast<DWORD>(record.size()), reinterpret_cast<BYTE*>(record.data())}, cipher{};
    const auto flags = CRYPTPROTECT_UI_FORBIDDEN;
    const bool ok = encrypt
        ? CryptProtectData(&data, nullptr, &entropy, nullptr, nullptr, flags, &cipher) != FALSE
        : CryptUnprotectData(&data, nullptr, &entropy, nullptr, nullptr, flags, &cipher) != FALSE;
    if (!ok) throw std::runtime_error("fixture DPAPI failed");
    std::string result = encrypt ? magic : std::string{};
    result.append(reinterpret_cast<const char*>(cipher.pbData), cipher.cbData);
    LocalFree(cipher.pbData);
    return result;
}
} // namespace dock_fixture
