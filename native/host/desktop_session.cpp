#include "desktop_session.h"
#include "last_frame.h"
#include "monitor.h"

#include <utility>

namespace vitra {

DesktopSession::DesktopSession(HWND owner, HWND surface, HMONITOR monitor, SIZE extent,
                               DesktopView initial, UINT_PTR generation, std::shared_ptr<winrt::handle> cancellation)
    : stop(std::move(cancellation)), view(initial), input(owner), epoch(generation)
{
    if (!stop || !stop->get()) throw winrt::hresult_invalid_argument();
    motion.attach(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    winrt::check_bool(motion.get());
    worker = std::thread([this, surface, monitor, extent] {
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            try {
                run(surface, monitor, extent);
            } catch (...) {
                winrt::uninit_apartment();
                throw;
            }
            winrt::uninit_apartment();
        } catch (...) {
            if (!cancelled()) failure = winrt::to_hresult();
            cancel();
        }
        // All borrowed and owned textures, the DComp target and the pool are gone.
        finished = true;
        PostMessageW(input, changed, epoch, 0);
    });
}

DesktopSession::~DesktopSession()
{
    cancel();
    if (worker.joinable()) worker.join();
}

void DesktopSession::cancel() { SetEvent(stop->get()); }
bool DesktopSession::cancelled() const { return WaitForSingleObject(stop->get(), 0) != WAIT_TIMEOUT; }

bool DesktopSession::timedOut(ULONGLONG now) const
{
    const auto last = heartbeat.load();
    return (!presented && now >= started + 3000) || (presented && now >= last + 1500);
}

void DesktopSession::submit(DesktopView next)
{
    {
        std::lock_guard lock(mutex);
        view = next;
    }
    SetEvent(motion.get());
}

void DesktopSession::run(HWND surface, HMONITOR monitor, SIZE extent)
{
    if (cancelled()) return;
    Lens lens(surface, monitor);
    if (cancelled()) return;
    MonitorCapture source(lens.gpu(), monitor, extent.cx, extent.cy, stop->get());
    LastFrame cache;
    const HANDLE events[]{stop->get(), source.event(), motion.get()};
    ULONGLONG busySince{};
    while (!cancelled()) {
        heartbeat = GetTickCount64();
        // A heartbeat checks device removal without redrawing static content.
        const DWORD reason = WaitForMultipleObjects(3, events, FALSE, busySince ? 4 : 500);
        if (reason == WAIT_OBJECT_0 || cancelled()) return;
        winrt::check_bool(reason != WAIT_FAILED);
        winrt::check_hresult(lens.gpu().device->GetDeviceRemovedReason());
        if (source.lost()) throw winrt::hresult_error(DXGI_ERROR_ACCESS_LOST);
        if (reason == WAIT_TIMEOUT && !busySince) continue;

        if (reason == WAIT_OBJECT_0 + 1 && !cancelled()) {
            const bool taken = source.take([&](ID3D11Texture2D* frame) {
                if (!cancelled()) cache.copy(lens.gpu(), frame);
            });
            if (!taken && !busySince) continue;
        }
        if (!cache.get() || cancelled()) continue;
        DesktopView latest;
        {
            std::lock_guard lock(mutex);
            latest = view;
        }
        if (source.lost()) throw winrt::hresult_error(DXGI_ERROR_ACCESS_LOST);
        if (cancelled()) return;
        if (!lens.drawDesktop(latest.geometry, latest.material, cache.get(), latest.params)) {
            const auto now = GetTickCount64();
            if (!busySince) busySince = now;
            if (now - busySince >= 1000) throw winrt::hresult_error(DXGI_ERROR_WAIT_TIMEOUT);
            continue;
        }
        busySince = 0;
        if (source.lost()) throw winrt::hresult_error(DXGI_ERROR_ACCESS_LOST);
        if (cancelled()) return;
        // Only a successful, non-busy present may acknowledge a command. Further
        // frames for the same command (motion or desktop updates) need no receipt.
        const auto previous = lastPresented.exchange(latest.params.seq);
        const bool first = !presented.exchange(true);
        if ((first || previous != latest.params.seq) && !cancelled() && !source.lost())
            PostMessageW(input, changed, epoch, 0);
    }
}

} // namespace vitra
