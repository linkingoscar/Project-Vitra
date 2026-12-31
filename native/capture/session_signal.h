#pragma once

#include <windows.h>
#include <winrt/base.h>

#include <atomic>
#include <memory>

namespace vitra {

// WGC may finish dispatching after revocation. Each delegate keeps only its
// own session's event alive, never a host pointer or a borrowed HANDLE.
class SessionSignal {
public:
    SessionSignal()
    {
        ready.attach(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        winrt::check_bool(ready.get());
    }

    HANDLE event() const noexcept { return ready.get(); }
    bool lost() const noexcept { return closed.load(); }
    unsigned takeArrivals() noexcept { return arrivals.exchange(0); }
    void fail() noexcept { closed.store(true); }
    void retire() noexcept { active.store(false); }

    static auto callback(const std::shared_ptr<SessionSignal>& signal, bool ended)
    {
        return [signal, ended](auto&&, auto&&) noexcept {
            if (!signal->active.load()) return;
            if (ended) signal->fail();
            else ++signal->arrivals;
            SetEvent(signal->event());
        };
    }

private:
    winrt::handle ready;
    std::atomic<bool> active{true}, closed{false};
    std::atomic<unsigned> arrivals{};
};

} // namespace vitra
