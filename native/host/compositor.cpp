#include "compositor.h"

#include <chrono>

namespace vitra {

void Compositor::start(HWND owner, HWND surface)
{
    worker = std::thread([=, this] {
        const auto hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (SUCCEEDED(hr)) {
            render(owner, surface);
            CoUninitialize();
        }
        PostMessageW(owner, stopped, 0, 0);
    });
}

void Compositor::submit(Frame frame)
{
    {
        std::lock_guard lock(mutex);
        pending = std::move(frame);
    }
    wake.notify_one();
}

void Compositor::stop()
{
    {
        std::lock_guard lock(mutex);
        closing = true;
    }
    wake.notify_one();
}

Compositor::~Compositor()
{
    stop();
    if (worker.joinable()) worker.join();
}

void Compositor::render(HWND owner, HWND surface)
{
    using namespace std::chrono;
    std::unique_ptr<Lens> lens;
    HMONITOR monitor{};
    Backdrop uploaded;
    auto ready = [&] { return closing || pending.has_value(); };
    auto deadline = steady_clock::time_point{};
    for (;;) {
        std::unique_lock lock(mutex);
        wake.wait(lock, ready);
        if (closing) return;
        const Frame frame = std::move(*pending);
        pending.reset();
        lock.unlock();

        bool success = false;
        try {
            if (frame.material == Material::Solid) {
                lens.reset();
                uploaded.reset();
                deadline = {};
                continue;
            }
            if (!lens || frame.monitor != monitor) {
                lens.reset();
                uploaded.reset();
                monitor = frame.monitor;
                lens = std::make_unique<Lens>(surface, monitor);
            }
            if (frame.background != uploaded) {
                lens->setBackdrop(*frame.background, frame.width, frame.height);
                uploaded = frame.background;
            }
            if (deadline == steady_clock::time_point{}) deadline = steady_clock::now() + 1s;
            while (!(success = lens->draw(frame.geometry, frame.material)) && steady_clock::now() < deadline) {
                std::unique_lock wait(mutex);
                if (wake.wait_for(wait, 4ms, ready)) break;
            }
            if (!success && steady_clock::now() < deadline) continue; // Superseded during a busy present.
        } catch (...) {
            OutputDebugStringW(L"Vitra: graphics unavailable, using solid material.\n");
        }
        if (!success) {
            lens.reset();
            uploaded.reset();
        }
        deadline = {};
        PostMessageW(owner, presented, frame.serial, success);
    }
}

} // namespace vitra
