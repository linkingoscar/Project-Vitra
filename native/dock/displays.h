#pragma once
#include <windows.h>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace vitra::dock {
struct Screen {
    HMONITOR handle{};
    uint64_t key{};
    bool primary{};
    std::wstring label;
};

// The old single-screen profile follows its original monitor while attached,
// falling back to the primary. Never remap a satellite onto a different monitor.
HMONITOR resolveScreen(const std::vector<Screen>& connected, uint64_t home, uint64_t satellite);

class Displays {
public:
    using Screens = std::vector<Screen> (*)();
    static constexpr UINT stopForPresentation = WM_APP + 65;
    explicit Displays(Screens enumerate = nullptr);
    ~Displays();
    bool start(HWND owner);
    bool configure();
    void refresh(bool spawn);
    void present(bool enable);
    void ready();
    // Each generation is confirmed only after the local visual is hidden and
    // its capture worker is joined. A late acknowledgement cannot cover F4 twice.
    LONG requested() const;
    volatile LONG* cancellation() const;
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
    bool enabled() const { return home != 0; }
private:
    struct Channel;
    struct Child;
    Screens enumerate;
    HWND input{}, parent{};
    HMONITOR current{};
    uint64_t home{};
    UINT_PTR generation{};
    HANDLE instance{}, ownerProcess{};
    std::unique_ptr<Channel> incoming;
    std::map<uint64_t, std::unique_ptr<Child>> running;
    LONG round{};
    ULONGLONG began{};
    bool active{}, spawnAllowed{};
    void releaseWhenStopped(Child& child);
    void stop(Child& child);
    void launch(Child& child, uint64_t key);
};
} // namespace vitra::dock
