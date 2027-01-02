#pragma once

#include "../contracts.h"
#include "../../i9/recovery.h"
#include <windows.h>
#include <memory>

using VgShellPlan = int32_t (__cdecl *)(uint32_t mode, uint32_t flags, uint32_t visible);
extern "C" int32_t __cdecl vg_guard_entry(VgShellPlan plan);

namespace vitra::e15 {

// UI thread only, main Dock only. The separately launched guard owns the
// session's system writes. A release never hides anything synchronously.
class ShellManager {
public:
    ShellManager();
    ~ShellManager();
    ShellManager(const ShellManager&) = delete;
    ShellManager& operator=(const ShellManager&) = delete;
    bool start(HWND owner, ShellMode preference, bool ready);
    bool select(ShellMode preference);
    ShellStatus status() const;
    i9::RecoveryResult recovery() const;
    void tick(bool ready);
    bool reveal(uint64_t request);
    void release(uint64_t request);
    void stop();
#ifdef VITRA_GUARD_FIXTURE
    HANDLE child() const;
#endif
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace vitra::e15
