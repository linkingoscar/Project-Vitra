#pragma once
#include "guard_port.h"
#include "../../i9/recovery.h"
#include "secure_profile.h"
#include <atomic>
#include <cstring>

namespace vitra::e15::guard {

enum class Load { Missing, Valid, Failed };
using i9::RecoveryResult;
using i9::RecoveryJournal;
using i9::RecoveryReadback;
using i9::RecoveryFailure;

inline uint64_t nextOperation()
{
    static std::atomic_uint64_t serial{birth(GetCurrentProcess())};
    return ++serial;
}

class Journal {
    std::filesystem::path path;
    Load unavailable{Load::Failed};
public:
    Journal()
    {
#ifdef VITRA_GUARD_FIXTURE
        wchar_t name[MAX_PATH]{};
        const auto n = GetEnvironmentVariableW(L"VITRA_GUARD_TEMP", name, ARRAYSIZE(name));
        if (!n || n >= ARRAYSIZE(name)) return;
        std::filesystem::path dir(name);
        if (!dir.is_absolute() || !dir.filename().wstring().starts_with(L"VitraGuard-")) return;
#else
        PWSTR folder{};
        if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DONT_VERIFY, nullptr, &folder))) return;
        std::filesystem::path dir(folder);
        CoTaskMemFree(folder);
        if (GetDriveTypeW(dir.root_path().c_str()) != DRIVE_FIXED) return;
        dir /= L"Vitra";
        // Do not create the profile while merely probing an old record.
        // The Dock's configuration owner provisions its own folder first.
#endif
        const auto attrs = GetFileAttributesW(dir.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) {
            const auto error = GetLastError();
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) unavailable = Load::Missing;
            return;
        }
        if (!(attrs & FILE_ATTRIBUTE_DIRECTORY) || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return;
        path = dir / (L"shell-restore-" + std::to_wstring(session()) + L".bin");
    }

    Load read(Snapshot& s) const
    {
        if (path.empty()) return unavailable;
        Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!file) return GetLastError() == ERROR_FILE_NOT_FOUND ? Load::Missing : Load::Failed;
        BY_HANDLE_FILE_INFORMATION info{};
        std::array<BYTE, 4096> raw{};
        DWORD count{};
        if (!GetFileInformationByHandle(file.value, &info) || info.nNumberOfLinks != 1 ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
            info.nFileSizeHigh || !info.nFileSizeLow || info.nFileSizeLow > raw.size() ||
            !ReadFile(file.value, raw.data(), info.nFileSizeLow, &count, nullptr) ||
            count != info.nFileSizeLow) return Load::Failed;
        DATA_BLOB src{count, raw.data()};
        // Reuse the Dock's DPAPI lifetime. The recovery journal cannot
        // depend on a user profile scope that may already be revoked.
        preferences::Buffer decoded;
        if (!CryptUnprotectData(&src, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
                                &decoded.data) || decoded.data.cbData != sizeof(s)) return Load::Failed;
        std::memcpy(&s, decoded.data.pbData, sizeof(s));
        if (s.schema != Snapshot{}.schema || !s.generation || !s.explorer || !s.pid ||
            !s.sessionId || s.sessionId != session() || !s.count || s.count > s.bars.size() ||
            s.original > 3 || s.target > 3 || ((s.original ^ s.target) & ~1u) || s.hide > 1 ||
            s.autoArmed > 1 || (!s.hide && s.barsArmed) || (uint64_t(s.barsArmed) >> s.count))
            return Load::Failed;
        for (DWORD i = 0; i < s.count; ++i)
            if (s.bars[i].visible > 1 || !s.bars[i].hwnd) return Load::Failed;
        return Load::Valid;
    }

    bool create(const Snapshot& s, const Snapshot* previous = nullptr) const
    {
        if (path.empty()) return false;
        DATA_BLOB src{sizeof(s), reinterpret_cast<BYTE*>(const_cast<Snapshot*>(&s))};
        preferences::Buffer encoded;
        if (!CryptProtectData(&src, L"Vitra Shell", nullptr, nullptr, nullptr,
                              CRYPTPROTECT_UI_FORBIDDEN, &encoded.data)) return false;
        const auto temp = path.wstring() + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
        Handle file(CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr));
        if (!file) return false;
        DWORD count{};
        const bool synced = WriteFile(file.value, encoded.data.pbData, encoded.data.cbData, &count, nullptr) &&
                            count == encoded.data.cbData && FlushFileBuffers(file.value);
        file.reset();
        // Only advance the exact record we read back under this session's lease.
        Snapshot prior{};
        if (!synced || (previous && (read(prior) != Load::Valid || prior != *previous)) ||
            !MoveFileExW(temp.c_str(), path.c_str(),
                         MOVEFILE_WRITE_THROUGH | (previous ? MOVEFILE_REPLACE_EXISTING : 0))) {
            DeleteFileW(temp.c_str());
            return false;
        }
        Snapshot proof{};
        return read(proof) == Load::Valid && proof == s;
    }

    bool clear(const Snapshot& s) const
    {
        Snapshot proof{};
        return read(proof) == Load::Valid && proof == s &&
               DeleteFileW(path.c_str());
    }

    // At most one writer is alive in a session. Existing taskbar windows
    // are still validated separately. Never restore by PID or HWND alone.
    RecoveryResult restore(uint64_t expected = 0, const Snapshot* memory = nullptr) const
    {
        using Read = RecoveryReadback;
        RecoveryResult result{nextOperation(), expected};
        const auto fail = [&](RecoveryFailure reason) {
            result.failure = reason;
            return result;
        };
        Snapshot saved{};
        auto loaded = read(saved);
        if (loaded == Load::Missing) {
            if (!memory) {
                result.journal = RecoveryJournal::Missing;
                if (expected) return fail(RecoveryFailure::Journal);
                result.taskbar = result.workspace = Read::Unchanged;
                return result;
            }
            saved = *memory;
        } else if (loaded != Load::Valid) {
            result.journal = RecoveryJournal::Failed;
            return fail(RecoveryFailure::Journal);
        }
        result.journal = RecoveryJournal::Pending;
        if (expected && expected != saved.generation) return fail(RecoveryFailure::UnknownOwner);
        result.lease = saved.generation;
        const auto disk = saved;
        if (memory) {
            // The live writer may know that a prepared write was cancelled
            // even if a disk error prevented disarming it. Its copy may
            // narrow ownership, never authorize a different record.
            saved.autoArmed &= memory->autoArmed;
            saved.barsArmed &= memory->barsArmed;
            if (saved != *memory) return fail(RecoveryFailure::UnknownOwner);
            // If the original disappeared, keep a retryable record through
            // a second failure. Never replace another or unreadable record.
            if (loaded == Load::Missing) {
                if (create(saved)) loaded = Load::Valid;
                else {
                    Snapshot proof{};
                    if (read(proof) != Load::Missing) return fail(RecoveryFailure::Journal);
                }
            }
        }
        const auto retire = [&] {
            Snapshot proof{};
            if ((loaded != Load::Missing && !clear(disk)) || read(proof) != Load::Missing)
                return fail(RecoveryFailure::Journal);
            result.journal = RecoveryJournal::Retired;
            return result;
        };
        if (!saved.autoArmed && !saved.barsArmed) {
            result.taskbar = result.workspace = Read::Unchanged;
            return retire();
        }
        Snapshot live{};
        if (!collect(live)) return fail(RecoveryFailure::UnknownOwner);
        // Once Explorer has been recreated, the window changes no longer
        // exist. An old record cannot authorize a write to a new generation.
        if (live.explorer != saved.explorer || live.pid != saved.pid ||
            live.bars[0].hwnd != saved.bars[0].hwnd) {
            result.taskbar = result.workspace = Read::Relinquished;
            return retire();
        }
        bool restored = true, external = false;
        if (saved.hide) {
            for (DWORD i = saved.count; i-- > 0;) {
                if (!(saved.barsArmed & (1u << i)) || !saved.bars[i].visible) continue;
                DWORD j{};
                while (j < live.count && live.bars[j].hwnd != saved.bars[i].hwnd) ++j;
                if (j == live.count) external = true;
                else if (!visible(live, j, true)) restored = false;
            }
        }
        const auto bits = flags(live);
        if (!bits) return fail(RecoveryFailure::Readback);
        // A live lease can see the user reset just the auto-hide bit
        // between the last guard poll and a loss of entry readiness.
        external = external || (memory && *bits != saved.target) || ((*bits ^ saved.target) & ~1u) != 0;
        DWORD desired = *bits;
        if (saved.autoArmed && ((saved.target ^ saved.original) & 1)) {
            // A user change to any other Shell bit must survive rollback.
            if (!((*bits ^ saved.target) & 1)) {
                desired = (*bits & ~1u) | (saved.original & 1u);
                if (flags(live, desired) != desired) restored = false;
            }
        } else if (*bits != saved.original) external = true;
        if (!restored) return fail(RecoveryFailure::Write);
        if (!sameBars(live) || flags(live) != desired) return fail(RecoveryFailure::Readback);
        result.taskbar = external ? Read::Relinquished : Read::Restored;
        result.workspace = Read::Unchanged;
        if (saved.autoArmed) {
            result.workspace = Read::Unknown;
            const auto until = GetTickCount64() + 450;
            const bool autoHide = (desired & 1u) != 0;
            while (!workspaceMatches(live, autoHide) && GetTickCount64() < until) Sleep(15);
            if (!workspaceMatches(live, autoHide) || !sameBars(live) || flags(live) != desired)
                return fail(RecoveryFailure::Readback);
            result.workspace = Read::Restored;
        }
        for (DWORD i = 0; i < saved.count; ++i) {
            if ((saved.barsArmed & (1u << i)) && saved.bars[i].visible && validBar(saved, i) &&
                !IsWindowVisible(saved.bars[i].hwnd)) {
                result.taskbar = Read::Unknown;
                return fail(RecoveryFailure::Readback);
            }
        }
        return retire();
    }
};
} // namespace vitra::e15::guard
