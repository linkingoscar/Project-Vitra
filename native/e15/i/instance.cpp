#include "instance.h"
#include "identity.h"
#include "profile_directory.h"

#include <wincrypt.h>
#include <memory>
#include <string>

namespace vitra::e15 {
namespace {
struct Handle {
    HANDLE value{};
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};

std::wstring instanceName()
{
    Handle token;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token.value)) return {};
    alignas(TOKEN_USER) BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
    DWORD used{};
    if (!GetTokenInformation(token.value, TokenUser, buffer, sizeof(buffer), &used)) return {};
    const auto sid = reinterpret_cast<const TOKEN_USER*>(buffer)->User.Sid;
    if (!IsValidSid(sid)) return {};
    std::string identity(reinterpret_cast<const char*>(sid), GetLengthSid(sid));

    // The Vitra folder can be absent on the first launch. Resolve its parent
    // without creating or locking the store. An unreadable parent retains a
    // deterministic path, and a missing profile gets a separate solid scope.
    auto root = dock::profileRoot();
    if (!root.empty()) {
        Handle directory;
        directory.value = CreateFileW(root.parent_path().c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (directory.value != INVALID_HANDLE_VALUE) {
            std::wstring path(32768, L'\0');
            const auto n = GetFinalPathNameByHandleW(directory.value, path.data(), DWORD(path.size()),
                                                      FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
            if (n && n < path.size()) root = std::filesystem::path(path.substr(0, n)) / root.filename();
        }
        const auto path = dock::identity::imagePath(root.native());
        const auto fold = [&](wchar_t* out, int size) {
            return LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, path.data(), int(path.size()),
                                 out, size, nullptr, nullptr, 0);
        };
        const int size = fold(nullptr, 0);
        if (!size) return {};
        std::wstring key(size_t(size), L'\0');
        if (fold(key.data(), size) != size) return {};
        identity.append(reinterpret_cast<const char*>(key.data()), key.size() * sizeof(wchar_t));
    }
    // As for tray preferences, never put private names in a shared identifier.
    BYTE digest[32]{};
    DWORD length = sizeof(digest);
    if (!CryptHashCertificate2(L"SHA256", 0, nullptr, reinterpret_cast<const BYTE*>(identity.data()),
                               DWORD(identity.size()), digest, &length) || length != sizeof(digest)) return {};
    constexpr wchar_t hex[] = L"0123456789abcdef";
    std::wstring name = L"Local\\VitraDock-main-";
    for (const auto octet : digest) {
        name += hex[octet >> 4];
        name += hex[octet & 15];
    }
    return name;
}

// The page is the lease. The first creator owns its zero-initialized view for
// the whole process, independent of the startup journal and the display group.
struct Instance {
    Handle wake, lease;
    LONG64* tick{};
    ~Instance() { if (tick) UnmapViewOfFile(tick); }
};
std::unique_ptr<Instance> owner;

int32_t claim()
{
    const auto& selector = dock::displaySelector();
    if (!selector.valid) return -1;
    if (selector.key) return 1; // Preflight already checked the inherited channel.
    const auto name = instanceName();
    if (name.empty()) return -1;
    auto channel = std::make_unique<Instance>();
    // Open the wake first so the winner of two concurrent starts is always
    // reachable. Only the lease decides ownership. No PID or HWND is trusted.
    channel->wake.value = CreateEventW(nullptr, FALSE, FALSE, (name + L"-focus").c_str());
    if (!channel->wake.value) return -1;
    SetLastError(ERROR_SUCCESS);
    channel->lease.value = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                                              0, sizeof(LONG64), name.c_str());
    const bool secondary = GetLastError() == ERROR_ALREADY_EXISTS;
    if (!channel->lease.value) return -1;
    channel->tick = static_cast<LONG64*>(MapViewOfFile(channel->lease.value, FILE_MAP_WRITE,
                                                       0, 0, sizeof(LONG64)));
    if (!channel->tick) return -1;
    if (secondary) {
        // Keep the old page alive through SetEvent. A successor cannot
        // inherit this request even if the old event briefly outlives it.
        InterlockedExchange64(channel->tick, LONG64(GetTickCount64()));
        return SetEvent(channel->wake.value) ? 0 : -1;
    }
    owner = std::move(channel);
    return 1;
}
} // namespace

HANDLE activationEvent() noexcept
{
    return owner ? owner->wake.value : nullptr;
}

bool consumeActivation() noexcept
{
    if (!owner) return false;
    const auto issued = ULONGLONG(InterlockedExchange64(owner->tick, 0));
    return issued && GetTickCount64() - issued <= 2000;
}
} // namespace vitra::e15

extern "C" int32_t __cdecl vg_claim_dock_instance(void)
{
    try {
        static const auto result = vitra::e15::claim();
        return result;
    } catch (...) { return -1; }
}
