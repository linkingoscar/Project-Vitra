#pragma once

#include "render/gpu.h"

#include <functional>
#include <memory>

namespace vitra {

// Single-owner MTA session. Construct only after consent and window exclusion.
class MonitorCapture {
public:
    MonitorCapture(const atrium::Gpu& gpu, HMONITOR monitor, int width, int height, HANDLE cancel);
    ~MonitorCapture();
    MonitorCapture(const MonitorCapture&) = delete;
    MonitorCapture& operator=(const MonitorCapture&) = delete;

    HANDLE event() const noexcept; // Borrowed auto-reset handle for frame arrival or loss.
    bool lost() const noexcept;
    // False means no frame is queued. The texture is valid only inside consume.
    bool take(const std::function<void(ID3D11Texture2D*)>& consume);

private:
    struct State;
    std::unique_ptr<State> state;
};

} // namespace vitra
