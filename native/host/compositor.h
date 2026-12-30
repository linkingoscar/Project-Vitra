#pragma once

#include "lens.h"

#include <condition_variable>
#include <mutex>
#include <thread>

namespace vitra {

using Backdrop = std::shared_ptr<const std::vector<std::uint32_t>>;
struct Frame {
    Geometry geometry;
    Material material;
    Backdrop background;
    int width, height;
    HMONITOR monitor;
    UINT_PTR serial;
};

// The UI never waits for Present. At most one snapshot queues behind the GPU.
class Compositor {
public:
    static constexpr UINT presented = WM_APP + 1, stopped = WM_APP + 2;
    void start(HWND owner, HWND surface);
    void submit(Frame frame);
    void stop();
    ~Compositor();

private:
    void render(HWND owner, HWND surface);
    std::mutex mutex;
    std::condition_variable wake;
    std::optional<Frame> pending;
    bool closing{};
    std::thread worker;
};

} // namespace vitra
