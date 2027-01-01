#pragma once
#include "guard_port.h"
#include "secure_profile.h"
#include <cstring>

namespace vitra::e15::guard {

enum class Load { Missing, Valid, Failed };

class Journal {
    std::filesystem::path path;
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
        if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) ||
            (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return;
        path = dir / (L"shell-restore-" + std::to_wstring(session()) + L".bin");
    }

    Load read(Snapshot& s) const
    {
        if (path.empty()) return Load::Failed;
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
    bool restore(uint64_t expected = 0, const Snapshot* memory = nullptr) const
    {
        Snapshot saved{};
        const auto loaded = read(saved);
        if (loaded == Load::Missing) {
            if (!memory) return !expected;
            saved = *memory;
        } else if (loaded != Load::Valid) return false;
        if (expected && expected != saved.generation) return false;
        const auto disk = saved;
        if (memory) {
            // The live writer may know that a prepared write was cancelled
            // even if a disk error prevented disarming it. Its copy may
            // narrow ownership, never authorize a different record.
            saved.autoArmed &= memory->autoArmed;
            saved.barsArmed &= memory->barsArmed;
            if (saved != *memory) return false;
        }
        auto retire = [&] { return loaded == Load::Missing || clear(disk); };
        if (!saved.autoArmed && !saved.barsArmed) return retire();
        Snapshot live{};
        if (!collect(live)) return false;
        // Once Explorer has been recreated, the window changes no longer
        // exist. An old record cannot authorize a write to a new generation.
        if (live.explorer != saved.explorer || live.pid != saved.pid) return retire();
        bool restored = true;
        if (saved.hide) {
            for (DWORD i = saved.count; i-- > 0;) {
                if (!(saved.barsArmed & (1u << i)) || !saved.bars[i].visible || !validBar(saved, i)) continue;
                DWORD j{};
                while (j < live.count && live.bars[j].hwnd != saved.bars[i].hwnd) ++j;
                if (j == live.count || !visible(live, j, true)) restored = false;
            }
        }
        const auto bits = flags(live);
        if (!bits) return false;
        if (saved.autoArmed && ((saved.target ^ saved.original) & 1)) {
            // A user change to any other Shell bit must survive rollback.
            if (!((*bits ^ saved.target) & 1)) {
                const auto original = (*bits & ~1u) | (saved.original & 1u);
                if (flags(live, original) != original) restored = false;
            }
        }
        return restored && retire();
    }
};
} // namespace vitra::e15::guard
