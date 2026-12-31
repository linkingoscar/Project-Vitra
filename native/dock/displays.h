#pragma once
#include <windows.h>
#include <cstdint>
#include <map>
#include <vector>

namespace vitra::dock {
struct Screen {
    HMONITOR handle{};
    uint64_t key{};
    bool primary{};
};

// The old single-screen profile follows its original monitor while attached,
// falling back to the primary. Never remap a satellite onto a different monitor.
HMONITOR resolveScreen(const std::vector<Screen>& connected, uint64_t home, uint64_t satellite);

class Displays {
public:
    static constexpr UINT stopForPresentation = WM_APP + 65;
    ~Displays();
    bool start(HWND owner);
    bool configure();
    void refresh(bool spawn);
    void present();
    bool connected() const;
    HMONITOR screen() const { return current; }
    bool enabled() const { return home != 0; }
private:
    HWND input{}, parent{};
    HMONITOR current{};
    uint64_t home{};
    UINT_PTR generation{};
    HANDLE instance{}, ownerProcess{};
    std::map<uint64_t, HANDLE> running;
    void stop(uint64_t key);
};
} // namespace vitra::dock
