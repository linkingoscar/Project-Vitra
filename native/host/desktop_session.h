#pragma once

#include "lens.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <thread>

namespace vitra {
namespace dock { class Displays; }

struct DesktopView {
    Geometry geometry;
    Material material;
    VgCmd params{};
};

// One instance per consent. Its cancellation event cannot be reset or reused.
class DesktopSession {
public:
    static constexpr UINT changed = WM_APP + 11;

    DesktopSession(HWND input, HWND surface, HMONITOR monitor, SIZE extent, DesktopView initial, UINT_PTR epoch,
                   std::shared_ptr<winrt::handle> cancellation, const dock::Displays* groupStop = nullptr);
    ~DesktopSession();
    void submit(DesktopView next);
    void cancel();
    bool cancelled() const;
    bool ready() const { return presented && !cancelled(); }
    std::uint64_t presentedSeq() const { return ready() ? lastPresented.load() : 0; }
    bool done() const { return finished; }
    HRESULT error() const { return failure; }
    bool timedOut(ULONGLONG now) const;

private:
    void run(HWND surface, HMONITOR monitor, SIZE extent);
    std::shared_ptr<winrt::handle> stop;
    // Owned by Displays, which outlives the joined render thread.
    const dock::Displays* groupStop;
    winrt::handle motion;
    std::mutex mutex;
    DesktopView view;
    HWND input;
    UINT_PTR epoch;
    const ULONGLONG started = GetTickCount64();
    std::atomic<ULONGLONG> heartbeat{started};
    std::atomic<bool> presented{}, finished{};
    std::atomic<std::uint64_t> lastPresented{};
    std::atomic<HRESULT> failure{S_OK};
    std::thread worker;
};

} // namespace vitra
