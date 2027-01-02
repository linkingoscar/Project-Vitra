#pragma once
#include "shell_manager.h"
#include "guard_journal.h"
#include <vector>

namespace vitra::e15::guard {
using Mode = ShellMode;
using Issue = ShellIssue;

inline VgShellPlan plan{};
inline LONG read(volatile LONG& v) { return InterlockedCompareExchange(&v, 0, 0); }

struct Channel {
    uint64_t ownerBirth, generation;
    HWND owner;
    HANDLE process, request, reply, emergency, lease, restored;
    volatile LONG64 heartbeat;
    volatile LONG sequence, command, receipt, status, abort;
    // The owner may consume this copy only after the child has exited.
    Snapshot backup;
    DWORD taskbar, workspace;
    volatile LONG pending;
};

inline LONG pack(Mode mode, Issue issue)
{
    return LONG(mode) | (LONG(issue) << 8);
}

inline bool ownerWindow(HWND owner, DWORD pid)
{
    return pid && pidOf(owner) == pid && classIs(owner, L"VitraDockPanel");
}

inline bool expired(Channel& bus)
{
    const auto stamp = uint64_t(InterlockedCompareExchange64(&bus.heartbeat, 0, 0));
    return !stamp || GetTickCount64() - stamp >= heartbeatLimit || read(bus.abort) ||
           !ownerWindow(bus.owner, GetProcessId(bus.process)) ||
           WaitForSingleObject(bus.process, 0) != WAIT_TIMEOUT ||
           WaitForSingleObject(bus.emergency, 0) != WAIT_TIMEOUT;
}

enum class Order : LONG { Standby, Coexist, Fusion, Immersive, Reveal, Stop };

// Only this process writes while the owner and guard are both running.
// Keep one record per transaction. Never overlap temporary reveals with an
// active hide, even if a request or Explorer notification was coalesced.
class Writer {
    Channel& bus;
    Journal journal;
    Snapshot saved{};
    bool active{}, reverting{};
    Order requested{Order::Coexist};
    uint64_t lastHide{};
    unsigned rehideCount{}, recoveryRetries{};

    void publish(Mode effective, Issue issue)
    {
        InterlockedExchange(&bus.status, pack(effective, issue));
    }

    bool rollback(Issue issue)
    {
        if (active) {
            const auto result = journal.restore(bus.generation, &saved);
            if (!result.settled()) {
                reverting = true;
                publish(Mode::Unknown, Issue::RecoveryPending);
                return false;
            }
            active = reverting = false;
            recoveryRetries = 0;
            if (result.relinquished()) issue = Issue::UserOverride;
            bus.taskbar = DWORD(issue == Issue::UserOverride ? RecoveryReadback::Relinquished : result.taskbar);
            bus.workspace = DWORD(result.workspace);
            InterlockedExchange(&bus.pending, 0);
        }
        publish(Mode::Coexist, issue);
        return true;
    }

    bool advance(const Snapshot& next)
    {
        if (!journal.create(next, &saved)) return false;
        saved = next;
        return true;
    }

    bool begin()
    {
        if (expired(bus)) return false;
        Snapshot fresh{};
        if (!collect(fresh) || !fresh.bars[0].visible) {
            publish(Mode::Coexist, Issue::UnknownOwner);
            return false;
        }
        const auto bits = flags(fresh);
        if (!bits) {
            publish(Mode::Coexist, Issue::Unconfirmed);
            return false;
        }
        fresh.original = *bits;
        fresh.generation = bus.generation;
        const bool reveal = requested == Order::Reveal;
        const auto desired = reveal ? Mode::Coexist :
            requested == Order::Fusion ? Mode::Fusion : Mode::Immersive;
        // A visible tray must remain reachable even if the user's original
        // preference was auto-hide. This temporary change has its own backup.
        const int target = reveal ? int((*bits & ~1u) | 4u) : plan(uint32_t(desired), *bits, 1);
        if (target < 0 || target > 7 || ((DWORD(target) ^ *bits) & 2u) ||
            ((target & 4) == 0) != (desired == Mode::Immersive)) {
            publish(Mode::Coexist, Issue::Unconfirmed);
            return false;
        }
        fresh.hide = (target & 4) == 0;
        fresh.target = DWORD(target & 3);
        if (!journal.create(fresh)) {
            Snapshot check{};
            if (journal.read(check) == Load::Missing) publish(Mode::Coexist, Issue::BackupFailed);
            else publish(Mode::Unknown, Issue::RecoveryPending);
            return false;
        }
        saved = fresh;
        bus.backup = saved;
        bus.taskbar = bus.workspace = 0;
        InterlockedExchange(&bus.pending, 1);
        active = true;
        auto fail = [&] { rollback(Issue::Unconfirmed); return false; };
#ifdef VITRA_GUARD_FIXTURE
        if (GetPropW(saved.bars[0].hwnd, L"VitraFixturePreflightChange")) flags(saved, saved.target);
#endif
        if (expired(bus) || !sameBars(saved) || flags(saved) != saved.original) return fail();
        if (saved.original != saved.target) {
            auto next = saved;
            next.autoArmed = 1;
            if (!advance(next)) return fail();
            if (expired(bus) || flags(saved) != saved.original) {
                saved = fresh;
                return fail();
            }
            bus.backup.autoArmed = 1;
            if (flags(saved, saved.target) != saved.target) return fail();
        }
        if (!reveal) {
            const auto until = GetTickCount64() + 450;
            while (!released(saved) && GetTickCount64() < until) Sleep(15);
            if (!released(saved)) return fail();
        }
        for (DWORD i = 0; i < saved.count; ++i) {
            if (expired(bus) || !validBar(saved, i)) return fail();
            if (saved.hide && saved.bars[i].visible) {
                const auto previous = saved;
                auto next = saved;
                next.barsArmed |= 1u << i;
                if (!advance(next)) return fail();
#ifdef VITRA_GUARD_FIXTURE
                if (GetPropW(saved.bars[i].hwnd, L"VitraFixturePreHideChange")) visible(saved, i, false);
#endif
                if (expired(bus) || !validBar(saved, i) || !IsWindowVisible(saved.bars[i].hwnd)) {
                    saved = previous;
                    return fail();
                }
                bus.backup.barsArmed = saved.barsArmed;
                if (!visible(saved, i, false)) return fail();
            }
            if (reveal && saved.bars[i].visible && !visible(saved, i, true)) return fail();
        }
        if (expired(bus) || !sameBars(saved) || flags(saved) != saved.target ||
            (!reveal && !released(saved))) return fail();
        for (DWORD i = 0; i < saved.count; ++i)
            if (!!IsWindowVisible(saved.bars[i].hwnd) != (!saved.hide && !!saved.bars[i].visible))
                return fail();
        rehideCount = 0;
        publish(desired, Issue::None);
        return true;
    }

public:
    explicit Writer(Channel& state) : bus(state) {}

    bool startup()
    {
        // A record appearing after the main process's startup check must be
        // resolved explicitly before a new guard can take over.
        Snapshot record{};
        const bool ok = journal.read(record) == Load::Missing;
        publish(ok ? Mode::Coexist : Mode::Unknown, ok ? Issue::None : Issue::RecoveryPending);
        return ok;
    }

    void change(Order command)
    {
        requested = command;
        if (reverting || !rollback(Issue::None) ||
            read(bus.status) == pack(Mode::Coexist, Issue::UserOverride)) return;
        if (command == Order::Fusion || command == Order::Immersive || command == Order::Reveal) begin();
    }

    void check()
    {
        if (reverting) {
            // Once recovery has started, a half-restored bar must never
            // be hidden again by the ordinary reappearance monitor.
            if (recoveryRetries < 3) {
                ++recoveryRetries;
                rollback(Issue::Unconfirmed);
            }
            return;
        }
        if (!active) return;
        if (!sameBars(saved)) {
            // A replacement Explorer needs fresh entry checks and a new
            // lease. Never retry a hide from this guard on the new windows.
            rollback(Issue::UnknownOwner);
            return;
        }
        const auto actual = flags(saved);
        if (!actual || *actual != saved.target) {
            rollback(actual ? Issue::UserOverride : Issue::Unconfirmed);
            return;
        }
        if (!saved.hide) return;
        for (DWORD i = 0; i < saved.count; ++i) {
            if (!validBar(saved, i) || !IsWindowVisible(saved.bars[i].hwnd)) continue;
            if (GetTickCount64() - lastHide > 5000) rehideCount = 0;
            lastHide = GetTickCount64();
            if (!(saved.barsArmed & (1u << i)) || ++rehideCount > 8 || expired(bus) ||
                !visible(saved, i, false)) {
                rollback(Issue::Unconfirmed);
                return;
            }
        }
    }

    bool finish()
    {
        Snapshot proof{};
        return rollback(Issue::None) && journal.read(proof) == Load::Missing;
    }
};

inline int runGuard(HANDLE mapping)
{
    auto* bus = static_cast<Channel*>(MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_WRITE,
                                                   0, 0, sizeof(Channel)));
    if (!bus) return 1;
    struct Unmap { Channel* page; ~Unmap() { UnmapViewOfFile(page); } } unmap{bus};
    const auto process = bus->process;
    if (!bus->generation || !bus->ownerBirth || birth(process) != bus->ownerBirth || !sameUser(process) ||
        !imageIs(process, ownImage()) ||
        !ownerWindow(bus->owner, GetProcessId(process)) || expired(*bus)) return 1;
    DWORD inherited{};
    for (auto h : {mapping, process, bus->request, bus->reply, bus->lease, bus->emergency, bus->restored})
        if (!GetHandleInformation(h, &inherited) || !(inherited & HANDLE_FLAG_INHERIT)) return 1;
    HANDLE waits[]{process, bus->emergency, bus->request};
    Writer writer(*bus);
    if (!writer.startup()) return 1;
    SetEvent(bus->reply);
    for (;;) {
        const auto result = WaitForMultipleObjects(ARRAYSIZE(waits), waits, FALSE, 500);
        if (result == WAIT_FAILED || expired(*bus)) break;
        if (result == WAIT_OBJECT_0 + 2) {
            const LONG seq = read(bus->sequence);
            const auto cmd = Order(read(bus->command));
            if (cmd < Order::Coexist || cmd >= Order::Stop) break;
            writer.change(cmd);
            InterlockedExchange(&bus->receipt, seq);
            SetEvent(bus->reply);
        } else writer.check();
    }
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (writer.finish()) {
            SetEvent(bus->restored);
            return 0;
        }
        Sleep(200);
    }
    return 1;
}

// Reuse the display coordinator's explicit handle-list technique. Pass only
// an inheritable SYNCHRONIZE/QUERY owner handle and the private IPC objects.
inline HANDLE launch(HANDLE mapping, const Channel& s)
{
    const auto path = ownImage();
    if (path.empty()) return nullptr;
    std::wstring args = L"\"" + path + L"\" --vitra-guard=" + std::to_wstring(UINT_PTR(mapping));
    HANDLE handles[]{mapping, s.process, s.request, s.reply, s.emergency, s.lease, s.restored};
    SIZE_T length{};
    InitializeProcThreadAttributeList(nullptr, 1, 0, &length);
    if (!length) return nullptr;
    std::vector<BYTE> storage(length);
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &length)) return nullptr;
    PROCESS_INFORMATION pi{};
    const bool ok = UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                              handles, sizeof(handles), nullptr, nullptr) &&
        CreateProcessW(path.c_str(), args.data(), nullptr, nullptr, TRUE,
            EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr, nullptr, &startup.StartupInfo, &pi);
    DeleteProcThreadAttributeList(startup.lpAttributeList);
    for (HANDLE h : handles) SetHandleInformation(h, HANDLE_FLAG_INHERIT, 0);
    if (!ok) return nullptr;
    CloseHandle(pi.hThread);
    return pi.hProcess;
}
} // namespace vitra::e15::guard
