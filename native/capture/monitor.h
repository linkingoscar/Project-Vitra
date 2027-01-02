#pragma once

#include "render/gpu.h"
#include "vitra_damage.h"

#include <functional>
#include <memory>

namespace vitra {

// Single-owner MTA session. Construct only after consent and window exclusion.
class MonitorCapture {
public:
#ifdef VITRA_WGC_TEST_WINDOW
    MonitorCapture(const atrium::Gpu& gpu, HWND ownedTestWindow, int width, int height, HANDLE cancel);
    struct Sample {
        bool sdk{}, enabled{};
        unsigned arrivals{};
        double acquireUs{}, flushUs{}, releaseUs{};
    };
    Sample sample() const noexcept;
#else
    MonitorCapture(const atrium::Gpu& gpu, HMONITOR monitor, int width, int height, HANDLE cancel);
#endif
    ~MonitorCapture();
    MonitorCapture(const MonitorCapture&) = delete;
    MonitorCapture& operator=(const MonitorCapture&) = delete;

    HANDLE event() const noexcept; // Borrowed auto-reset handle for frame arrival or loss.
    bool lost() const noexcept;
    // False means no frame is queued. The texture is valid only inside consume.
    // The consumer returns whether a GPU copy needs submission before release.
    using Consumer = std::function<bool(ID3D11Texture2D*, const VgDamage&)>;
    bool take(const Consumer& consume);

private:
    struct State;
    std::unique_ptr<State> state;
};

} // namespace vitra
