#pragma once
#include <windows.h>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace vitra::dock {
// Adapter/target identifies one route in a scan, never a durable monitor ID.
struct DisplayPath {
    LUID adapter{};
    UINT target{};
    uint64_t interfaceKey{};
    DWORD model{};
};

struct Screen {
    HMONITOR handle{};
    uint64_t key{};
    bool primary{};
    std::wstring label;
    RECT monitor{}, work{}; // physical pixels under PerMonitorV2
    UINT dpi{};             // zero if unknown
    std::vector<DisplayPath> paths;
    bool incomplete{};      // legacy injected snapshots may omit path evidence
};

enum class ScreenIdentity { Unique, Incomplete, Collision, Clone, Rebind };
struct ScreenMatch {
    Screen screen;
    ScreenIdentity identity{};
    std::vector<uint64_t> candidates; // historical keys, suggestions only
};
struct DisplayTopology {
    uint64_t revision{};
    std::vector<ScreenMatch> matches;
    HMONITOR resolve(uint64_t home, uint64_t satellite) const;
};

// Owned values. The caller supplies a scan number independent of F4 and
// discards a late result before selecting any profile. No file or grant I/O.
std::vector<Screen> connectedDisplays();
DisplayTopology identifyDisplays(uint64_t revision, std::vector<Screen> screens,
                                 std::span<const Screen> history = {});

// The old single-screen profile follows its original monitor while attached,
// falling back to the primary. Never remap a satellite onto a different monitor.
HMONITOR resolveScreen(const std::vector<Screen>& connected, uint64_t home, uint64_t satellite);

class Displays {
public:
    struct Binding {
        size_t option{}, count{};
        uint64_t revision{}, version{}, from{}, to{}, profile{};
        DWORD model{};
        std::wstring prompt;
    };
    std::optional<Binding> rebinding(size_t option = 0) const;
    bool commitBinding(const Binding& request);
    uint64_t identityEpoch() const { return routeEpoch; }
    bool isolated() const { return quarantine; }
    using Screens = std::vector<Screen> (*)();
    using Clock = ULONGLONG (WINAPI*)();
    using Wake = BOOL (WINAPI*)(HWND, UINT, WPARAM, LPARAM);
    static constexpr UINT stopForPresentation = WM_APP + 65;
    explicit Displays(Screens enumerate = nullptr, Clock heartbeatClock = GetTickCount64,
                      Wake notify = PostMessageW);
    ~Displays();
    bool start(HWND owner);
    bool configure();
    void refresh(bool spawn);
    // Explicit, stop-only UI intent. Success means the worker signal was
    // latched, even if the coordinator cannot receive its optional wake.
    bool requestPresentation();
    void present(bool enable);
    void ready();
    void heartbeat();
    // The child publishes a current desktop surface, separate from its
    // process startup receipt. An absent edge never implies bottom docking.
    void desktopEdge(std::optional<unsigned> edge);
    std::optional<unsigned> desktopEdgeFor(uint64_t key) const;
    enum class Hub { Tray = 1, Restore };
    bool requestHub(Hub action);
    std::optional<Hub> takeHub();
    // Each generation is confirmed only after the local visual is hidden and
    // its capture worker is joined. A late acknowledgement cannot cover F4 twice.
    LONG requested() const;
    bool presentationRequested() const;
    // Safe from the capture worker. These views and the owner process handle
    // are fixed in start() and kept until AFTER every DesktopSession joins.
    // A worker only observes revocation, never an authorization to resume.
    bool stopPending() const
    {
        return (signal && InterlockedCompareExchange64(signal, 0, 0) > 0) ||
               (terminal && InterlockedCompareExchange(terminal, 0, 0)) ||
               (ownerProcess && WaitForSingleObject(ownerProcess, 0) != WAIT_TIMEOUT);
    }
    void acknowledge(LONG request);
    struct Report {
        unsigned ready{}, stopped{}, total{};
        std::wstring pending, unavailable;
        bool timeout{};
        std::wstring text() const;
    };
    Report poll(bool localStopped, bool allowStart = true);
    bool satellite() const { return parent != nullptr; }
    bool connected() const;
    HMONITOR screen() const { return current; }
    const DisplayTopology& topology() const { return scan; }
    bool enabled() const { return home != 0; }
private:
    struct Profile;
    std::unique_ptr<Profile> profile;
    uint64_t routeEpoch{};
    bool quarantine{};
    void route();
    bool setHome(uint64_t next);
    struct Channel;
    struct Child;
    Screens enumerate;
    Clock heartbeatClock;
    Wake wake;
    DisplayTopology scan;
    HWND input{}, parent{};
    HMONITOR current{};
    uint64_t home{};
    UINT_PTR generation{};
    HANDLE instance{}, ownerProcess{};
    HANDLE stopMapping{};
    volatile LONG64* signal{};
    volatile LONG* terminal{};
    DWORD uiThread{};
    std::unique_ptr<Channel> incoming;
    std::map<uint64_t, std::unique_ptr<Child>> running;
    LONG round{};
    ULONGLONG began{};
    bool active{}, spawnAllowed{};
    bool openSignal(HANDLE mapping);
    void wakeChildren();
    void stop(Child& child);
    void launch(Child& child, uint64_t key);
};
} // namespace vitra::dock
