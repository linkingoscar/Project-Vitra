#include "guard_runtime.h"
#include "shell_visibility.h"

#include <map>
#include <string_view>

namespace vitra::e15 {
namespace guard {

bool available()
{
#ifndef VITRA_GUARD_FIXTURE
    if (GetEnvironmentVariableW(L"CI", nullptr, 0) ||
        GetEnvironmentVariableW(L"GITHUB_ACTIONS", nullptr, 0)) return false;
#endif
    return true;
}

// Only vg_guard_entry on the primary enables local recovery. Safe mode may
// restore a previous transaction, but it never installs a takeover plan.
std::optional<RecoveryResult> startupRecovery;

RecoveryResult unconfirmed(RecoveryFailure failure, uint64_t lease = 0)
{
    RecoveryResult result{nextOperation(), lease};
    result.failure = failure;
    return result;
}

RecoveryResult recoverLocal()
{
    SetLastError(ERROR_SUCCESS);
    Handle exclusive(CreateMutexW(nullptr, FALSE, leaseName));
    if (!exclusive || GetLastError() == ERROR_ALREADY_EXISTS)
        return unconfirmed(RecoveryFailure::UnknownOwner);
    return Journal{}.restore();
}

int recoverNow()
{
    SetLastError(ERROR_SUCCESS);
    Handle exclusive(CreateMutexW(nullptr, FALSE, leaseName));
    const bool owned = GetLastError() != ERROR_ALREADY_EXISTS;
    if (!exclusive) return 1;
    Journal journal;
    if (owned) return journal.restore().settled() ? 0 : 1;
    // Never race an active guard, even for the independent recovery command.
    Handle request(OpenEventW(EVENT_MODIFY_STATE, FALSE, emergencyName));
    Handle restored(OpenEventW(SYNCHRONIZE, FALSE, restoredName));
    if (!request || !restored || !SetEvent(request.value)) return 1;
    if (WaitForSingleObject(restored.value, 3500) != WAIT_OBJECT_0) return 1;
    Snapshot saved{};
    return journal.read(saved) == Load::Missing ? 0 : 1;
}

int entry(VgShellPlan callback)
{
    int count{};
    auto args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!args) return 1;
    struct Free { wchar_t** p; ~Free() { LocalFree(p); } } free{args};
    constexpr std::wstring_view prefix = L"--vitra-guard=";
    bool restricted = !available();
    bool satellite = false;
    for (int n = 1; n < count; ++n) {
        const std::wstring_view arg(args[n]);
        if (arg.starts_with(L"--vitra-guard")) {
            if (restricted || !callback || count != 2 || !arg.starts_with(prefix)) return 1;
            const auto value = arg.substr(prefix.size());
            if (value.empty() || value.size() > 20 || value.find_first_not_of(L"0123456789") != value.npos)
                return 1;
            plan = callback;
            return runGuard(HANDLE(wcstoull(value.data(), nullptr, 10)));
        }
        if (arg == L"--restore-taskbar") return count == 2 && !restricted ? recoverNow() : 1;
        if (arg.starts_with(L"--display=")) satellite = true;
        if (arg == L"--safe-mode" || satellite) restricted = true;
    }
    if (!satellite && available()) {
        // A simultaneous loss of both processes may leave a record. A
        // running session's lease takes precedence over every new launch.
        startupRecovery = recoverLocal();
    }
    if (!restricted && callback) {
        // Only the real main Dock opts in. Synthetic and library callers
        // never reach this point; in particular they never open a journal.
        plan = callback;
    }
    return -1;
}

struct Connection {
    Handle lease, mapping, request, reply, emergency, restored, parent, child;
    Channel* bus{};
    ~Connection() { if (bus) UnmapViewOfFile(bus); }

    bool open(HWND owner, ShellIssue& issue)
    {
        issue = Issue::MissingGuard;
        if (!plan || !available() || !ownerWindow(owner, GetCurrentProcessId())) return false;
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        SetLastError(ERROR_SUCCESS);
        lease.reset(CreateMutexW(&sa, FALSE, leaseName));
        if (!lease || GetLastError() == ERROR_ALREADY_EXISTS) {
            issue = Issue::UnknownOwner;
            return false;
        }
        SetLastError(ERROR_SUCCESS);
        emergency.reset(CreateEventW(&sa, TRUE, FALSE, emergencyName));
        if (!emergency || GetLastError() == ERROR_ALREADY_EXISTS) return false;
        SetLastError(ERROR_SUCCESS);
        restored.reset(CreateEventW(&sa, TRUE, FALSE, restoredName));
        if (!restored || GetLastError() == ERROR_ALREADY_EXISTS) return false;
        mapping.reset(CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, sizeof(Channel), nullptr));
        request.reset(CreateEventW(&sa, FALSE, FALSE, nullptr));
        reply.reset(CreateEventW(&sa, FALSE, FALSE, nullptr));
        parent.reset(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, TRUE, GetCurrentProcessId()));
        if (!mapping || !request || !reply || !parent) return false;
        bus = static_cast<Channel*>(MapViewOfFile(mapping.value, FILE_MAP_WRITE, 0, 0, sizeof(Channel)));
        if (!bus) return false;
        bus->owner = owner;
        bus->ownerBirth = birth(GetCurrentProcess());
        bus->generation = nextOperation();
        bus->process = parent.value;
        bus->request = request.value;
        bus->reply = reply.value;
        bus->emergency = emergency.value;
        bus->restored = restored.value;
        bus->lease = lease.value;
        beat();
        child.reset(launch(mapping.value, *bus));
        if (!child || !wait(false)) {
            if (child) {
                abort();
                Snapshot record{};
                if (WaitForSingleObject(child.value, 0) != WAIT_OBJECT_0 ||
                    Journal{}.read(record) != Load::Missing) issue = Issue::RecoveryPending;
            }
            return false;
        }
        issue = Issue::None;
        return true;
    }

    void beat() { InterlockedExchange64(&bus->heartbeat, LONG64(GetTickCount64())); }
    bool alive() const { return child && WaitForSingleObject(child.value, 0) == WAIT_TIMEOUT; }
    bool stopping() const { return read(bus->abort) || WaitForSingleObject(emergency.value, 0) == WAIT_OBJECT_0; }

    bool wait(bool exit)
    {
        // Auto-hide may synchronously broadcast a work-area change to this
        // STA. Dispatch only sent messages; never run queued user commands
        // halfway through an ownership transition.
        HANDLE events[]{child.value, reply.value};
        const auto limit = GetTickCount64() + 3000;
        while (GetTickCount64() < limit) {
            const DWORD n = exit ? 1 : 2;
            const auto result = MsgWaitForMultipleObjectsEx(n, events, 100, QS_SENDMESSAGE, MWMO_INPUTAVAILABLE);
            if (result == WAIT_OBJECT_0) return exit;
            if (!exit && result == WAIT_OBJECT_0 + 1 && read(bus->receipt) == read(bus->sequence)) return true;
            if (result == WAIT_FAILED) return false;
            if (result == WAIT_OBJECT_0 + n) {
                MSG msg{};
                PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
            }
        }
        return false;
    }

    void abort()
    {
        InterlockedExchange(&bus->abort, 1);
        SetEvent(request.value);
    }

    RecoveryResult recover()
    {
        abort();
        // Never use the live guard's private backup until its process
        // handle is signalled. Hold the same lease through the final probe.
        if ((alive() && !wait(true)) || WaitForSingleObject(child.value, 0) != WAIT_OBJECT_0)
            return unconfirmed(RecoveryFailure::MissingGuard, bus->generation);
        // After the guard exits, consume one emergency request per attempt.
        // A later CLI request still wakes the UI owner of the retained lease.
        ResetEvent(emergency.value);
        Journal journal;
        Snapshot leftover{};
        RecoveryResult result;
        if (read(bus->pending)) {
            result = journal.restore(bus->generation, &bus->backup);
        } else if (journal.read(leftover) != Load::Missing) {
            result = journal.restore(bus->generation);
        } else if (bus->taskbar) {
            result = {nextOperation(), bus->generation, RecoveryJournal::Retired,
                      RecoveryReadback(bus->taskbar), RecoveryReadback(bus->workspace)};
        } else {
            result = {nextOperation(), 0, RecoveryJournal::Missing,
                      RecoveryReadback::Unchanged, RecoveryReadback::Unchanged};
        }
        if (result.settled()) SetEvent(restored.value);
        return result;
    }

    bool send(Order cmd)
    {
        if (!alive() || stopping()) return false;
        beat();
        InterlockedExchange(&bus->command, LONG(cmd));
        InterlockedIncrement(&bus->sequence);
        if (!SetEvent(request.value) || !wait(false)) {
            abort();
            return false;
        }
        return true;
    }
};
} // namespace guard

using namespace guard;

struct ShellManager::Impl {
    HWND owner{};
    ShellStatus state;
    RecoveryResult receipt{startupRecovery.value_or(RecoveryResult{})};
    std::unique_ptr<Connection> connection;
    std::unique_ptr<ShellVisibility> visibility;
    std::map<uint64_t, ShellVisibility::Reveal> tokens;
    uint64_t generation{};
    bool ready{}, busy{}, endRequested{}, rearm{}, deferredRestore{}, retaining{};

    bool guarded() const { return connection && connection->alive() && !connection->stopping(); }

    void sync()
    {
        state.guarded = guarded();
        state.reveals = unsigned(tokens.size());
        if (!state.guarded) return;
        const auto status = read(connection->bus->status);
        state.effective = Mode(status & 0xff);
        state.issue = Issue(status >> 8);
        if (state.issue == Issue::RecoveryPending && receipt.settled()) {
            receipt = unconfirmed(RecoveryFailure::Readback, connection->bus->generation);
            receipt.journal = RecoveryJournal::Pending;
        }
    }

    void close(Issue issue, bool retry = false)
    {
        if (visibility) visibility->stop();
        visibility.reset();
        tokens.clear();
        state.reveals = 0;
        rearm = false;
        if (connection) {
            receipt = connection->recover();
            // The mapping may be the only remaining undo record. A missing
            // journal cannot acknowledge this transaction on the next retry.
            retaining = !receipt.settled();
            if (!retaining) connection.reset();
        } else if (retry && startupRecovery) {
            // A prior process's lease may own the journal. Only the
            // independent command is allowed to signal a different owner.
            receipt = recoverLocal();
        }
        state.guarded = false;
        state.effective = receipt.settled() ? Mode::Coexist : Mode::Unknown;
        state.issue = !receipt.settled() ? Issue::RecoveryPending :
                      receipt.relinquished() ? Issue::UserOverride : issue;
    }

    bool command(Order cmd)
    {
        if (!connection || !connection->send(cmd)) {
            close(Issue::MissingGuard);
            return false;
        }
        sync();
        return state.guarded && state.issue == Issue::None;
    }

    bool apply(Mode mode)
    {
        if (mode == Mode::Unknown || endRequested) return false;
        if (mode != Mode::Coexist && (!receipt.settled() || state.issue == Issue::RecoveryPending)) return false;
        state.preference = mode;
        if (mode == Mode::Coexist) {
            close(Issue::None, true);
            return receipt.settled();
        }
        if (!ready) { close(Issue::UnreadyScreen); return false; }
        if (connection && (state.issue == Issue::UnknownOwner || state.issue == Issue::UserOverride))
            close(Issue::None);
        if (!guarded()) {
            if (connection) { close(Issue::MissingGuard); return false; }
            if (!receipt.settled()) return false;
            auto next = std::make_unique<Connection>();
            if (!next->open(owner, state.issue)) {
                if (state.issue == Issue::RecoveryPending || state.issue == Issue::UnknownOwner) {
                    state.effective = Mode::Unknown;
                    receipt = unconfirmed(state.issue == Issue::UnknownOwner ?
                                          RecoveryFailure::UnknownOwner : RecoveryFailure::MissingGuard);
                }
                return false;
            }
            connection = std::move(next);
        }
        if (visibility) visibility->stop();
        tokens.clear();
        rearm = false;
        visibility = std::make_unique<ShellVisibility>(++generation);
        if (!command(mode == Mode::Immersive ? Order::Immersive : Order::Fusion)) return false;
        return visibility->arm(generation);
    }

    struct Operation {
        Impl& manager;
        explicit Operation(Impl& m) : manager(m) { m.busy = true; }
        ~Operation()
        {
            if (manager.endRequested || manager.deferredRestore) {
                const bool retry = manager.deferredRestore;
                manager.deferredRestore = false;
                manager.state.preference = Mode::Coexist;
                manager.close(Issue::None, retry);
            }
            manager.busy = false;
        }
    };
};

ShellManager::ShellManager() : impl(std::make_unique<Impl>()) {}
ShellManager::~ShellManager() { stop(); }

bool ShellManager::start(HWND owner, Mode preference, bool ready)
{
    auto& m = *impl;
    if (!owner || m.owner) return false;
    m.owner = owner;
    m.ready = ready;
    if (m.state.preference == Mode::Coexist) preference = Mode::Coexist;
    m.state.preference = preference;
    if (!m.receipt.settled() || m.receipt.relinquished() || preference == Mode::Coexist) {
        m.close(Issue::None);
        if (preference != Mode::Coexist && m.receipt.failure == RecoveryFailure::UnknownOwner &&
            m.receipt.journal == RecoveryJournal::Unknown)
            m.state.issue = Issue::UnknownOwner;
        return preference == Mode::Coexist && m.receipt.settled();
    }
    return select(preference);
}

bool ShellManager::select(Mode preference)
{
    auto& m = *impl;
    if (!m.endRequested && !m.tokens.empty() && (preference == Mode::Fusion || preference == Mode::Immersive)) {
        // A profile update can arrive through the nested menu loop. Keep
        // Explorer visible until the last popup releases its own token.
        // tick() applies the latest preference, never the old hidden mode.
        if (!m.guarded() || !m.receipt.settled() || m.state.issue != Issue::None) return false;
        m.state.preference = preference;
        return true;
    }
    if (m.busy) {
        if (preference == Mode::Coexist) m.deferredRestore = true;
        return false;
    }
    Impl::Operation op(m);
    return m.apply(preference);
}

ShellStatus ShellManager::status() const { return impl->state; }
i9::RecoveryResult ShellManager::recovery() const { return impl->receipt; }

void ShellManager::tick(bool ready)
{
    auto& m = *impl;
    if (!m.owner || m.busy || m.endRequested) return;
    Impl::Operation op(m);
    const bool changed = m.ready != ready;
    m.ready = ready;
    if (m.connection) {
        if (!m.guarded()) {
            const bool requested = WaitForSingleObject(m.connection->emergency.value, 0) == WAIT_OBJECT_0;
            if (m.retaining) {
                // One fallback after a delayed exit. Further attempts require
                // an explicit menu action or a fresh independent request.
                if (WaitForSingleObject(m.connection->child.value, 0) != WAIT_OBJECT_0 ||
                    (!requested && m.receipt.failure != RecoveryFailure::MissingGuard)) return;
            }
            if (requested) m.state.preference = Mode::Coexist;
            m.close(requested ? Issue::None : Issue::MissingGuard);
            return;
        }
        m.connection->beat();
        m.sync();
        if (!ready) {
            // An external preference edit cancels automatic resumption for
            // this session, including after sleep or a display transition.
            m.close(m.state.issue == Issue::UserOverride ? Issue::UserOverride : Issue::UnreadyScreen);
            return;
        }
        if (m.rearm && m.visibility && m.visibility->shouldHide(m.generation)) {
            m.rearm = false;
            if (m.state.issue == Issue::None) m.apply(m.state.preference);
        }
    } else if (changed && ready && m.state.issue == Issue::UnreadyScreen) {
        m.apply(m.state.preference);
    }
}

bool ShellManager::reveal(uint64_t request)
{
    auto& m = *impl;
    if (!request || m.busy || m.endRequested || !m.ready || !m.guarded() || !m.visibility ||
        m.tokens.contains(request) || m.tokens.size() >= 32) return false;
    Impl::Operation op(m);
    m.sync();
    if (m.state.issue != Issue::None) return false;
    auto token = m.visibility->reveal(m.generation);
    if (!token || (m.tokens.empty() && !m.command(Order::Reveal))) return false;
    m.tokens.emplace(request, std::move(token));
    m.state.reveals = unsigned(m.tokens.size());
    return true;
}

void ShellManager::release(uint64_t request)
{
    auto& m = *impl;
    if (m.tokens.erase(request) && m.tokens.empty()) m.rearm = true;
    m.state.reveals = unsigned(m.tokens.size());
}

void ShellManager::stop()
{
    auto& m = *impl;
    if (m.endRequested) return;
    m.endRequested = true;
    if (m.busy) return;
    Impl::Operation op(m);
}

#ifdef VITRA_GUARD_FIXTURE
HANDLE ShellManager::child() const { return impl->connection ? impl->connection->child.value : nullptr; }
#endif
} // namespace vitra::e15

extern "C" int32_t __cdecl vg_guard_entry(VgShellPlan callback)
{
    try { return vitra::e15::guard::entry(callback); }
    catch (...) { return 1; }
}
