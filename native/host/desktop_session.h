#pragma once

#include "lens.h"

#include <atomic>
#include <mutex>
#include <thread>

namespace vitra {

struct DesktopView {
    Geometry geometry;
    Material material;
};

// One instance per consent. Its cancellation event cannot be reset or reused.
class DesktopSession {
public:
    static constexpr UINT changed = WM_APP + 11;

    DesktopSession(HWND input, HWND surface, HMONITOR monitor, SIZE extent, DesktopView initial, UINT_PTR epoch);
    ~DesktopSession();
    void submit(DesktopView next);
    void cancel();
    bool cancelled() const;
    bool ready() const { return presented && !cancelled(); }
    bool done() const { return finished; }
    HRESULT error() const { return failure; }
    bool timedOut(ULONGLONG now) const;

private:
    void run(HWND surface, HMONITOR monitor, SIZE extent);
    winrt::handle stop, motion;
    std::mutex mutex;
    DesktopView view;
    HWND input;
    UINT_PTR epoch;
    const ULONGLONG started = GetTickCount64();
    std::atomic<ULONGLONG> heartbeat{started};
    std::atomic<bool> presented{}, finished{};
    std::atomic<HRESULT> failure{S_OK};
    std::thread worker;
};

} // namespace vitra
