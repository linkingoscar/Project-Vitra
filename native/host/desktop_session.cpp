#include "desktop_session.h"
#include "displays.h"
#include "last_frame.h"
#include "capture_area.h"
#include "monitor.h"
#include "material_apartment.h"
#include "e15/g/layers.h"
#include "e15/g/timing.h"

#include <optional>
#include <utility>

namespace {
std::atomic<VgDamagePolicy> damagePolicy{};
}

extern "C" void __cdecl vg_register_damage(VgDamagePolicy policy)
{
    damagePolicy.store(policy);
}

extern "C" VgCopyPlan __cdecl vg_plan_damage(VgArea frame, VgArea storage, VgArea view, VgDamage changed)
{
    // Pure arithmetic on up to 16 rectangles. No controller round trip.
    const auto policy = damagePolicy.load();
    if (!policy || !changed.count || changed.count > VG_DAMAGE_LIMIT) return {};
    return policy(frame, storage, view, changed);
}

namespace vitra {

DesktopSession::DesktopSession(HWND owner, HWND surface, HMONITOR monitor, SIZE extent,
                               DesktopView initial, UINT_PTR generation, std::shared_ptr<winrt::handle> cancellation,
                               const dock::Displays* groupRequest)
    : stop(std::move(cancellation)), groupStop(groupRequest), view(initial), input(owner), epoch(generation)
{
    if (!stop || !stop->get()) throw winrt::hresult_invalid_argument();
    motion.attach(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    winrt::check_bool(motion.get());
    worker = std::thread([this, surface, monitor, extent] {
        try {
            MaterialApartment apartment;
            run(surface, monitor, extent);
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
bool DesktopSession::cancelled() const
{
    // Neither the coordinator nor the local UI pump is on the stop path.
    // Latch group revocation or owner loss on this one-shot session.
    if (groupStop && groupStop->stopPending()) SetEvent(stop->get());
    return WaitForSingleObject(stop->get(), 0) != WAIT_TIMEOUT;
}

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
    std::optional<MonitorCapture> source;
    const auto openSource = [&] { source.emplace(lens.gpu(), monitor, extent.cx, extent.cy, stop->get()); };
    openSource();
    LastFrame cache;
    // Each worker owns a single monitor and consent epoch. Never carry
    // redraw or retry state across a cancelled source.
    e15::g::LayerTrace layer(e15::Layer::Glass);
    const e15::Context generation{0, 0, 0, epoch};
    DesktopView latest{};
    CaptureArea region{};
    bool initialized = false;
    ULONGLONG lastComplete{};
    ULONGLONG busySince{}, seedDeadline{};
    while (!cancelled()) {
        const auto tick = GetTickCount64();
        heartbeat = tick;
        // A heartbeat checks device removal without redrawing static content.
        const HANDLE events[]{stop->get(), source->event(), motion.get()};
        DWORD wait = busySince ? 4 : 500;
        // Rebuilding a source and processing intervening motion consume part
        // of the same budget. Never round that deadline up by a heartbeat.
        if (seedDeadline) {
            if (tick >= seedDeadline) throw winrt::hresult_error(DXGI_ERROR_WAIT_TIMEOUT);
            if (seedDeadline - tick < wait) wait = DWORD(seedDeadline - tick);
        }
        const DWORD reason = WaitForMultipleObjects(3, events, FALSE, wait);
        if (reason == WAIT_OBJECT_0 || cancelled()) return;
        winrt::check_bool(reason != WAIT_FAILED);
        winrt::check_hresult(lens.gpu().device->GetDeviceRemovedReason());
        if (source->lost()) throw winrt::hresult_error(DXGI_ERROR_ACCESS_LOST);
        if (seedDeadline && GetTickCount64() >= seedDeadline)
            throw winrt::hresult_error(DXGI_ERROR_WAIT_TIMEOUT);
        if (reason == WAIT_TIMEOUT && !busySince) continue;

        // Frame arrival has wait priority over motion. Consume both so an
        // uninterrupted stream of out-of-view frames cannot starve commands.
        const bool submitted = reason == WAIT_OBJECT_0 + 2 || WaitForSingleObject(motion.get(), 0) == WAIT_OBJECT_0;
        if (!initialized || submitted) {
            {
                std::lock_guard lock(mutex);
                latest = view;
            }
            region = e15::g::region(latest.geometry, extent, true);
            initialized = true;
        }
        CopyResult copies{};
        if (reason == WAIT_OBJECT_0 + 1 && !cancelled()) {
            source->take([&](ID3D11Texture2D* frame, const VgDamage& damage) {
                if (cancelled()) return false;
                const auto now = GetTickCount64();
                // Bound any missed-damage drift without polling a static screen.
                VgCopyPlan plan{};
                if (cache.get() && now - lastComplete < 1000) {
                    plan = vg_plan_damage({0, 0, extent.cx, extent.cy}, asArea(region.storage),
                                          asArea(region.view), damage);
                }
                const auto update = cache.copy(lens.gpu(), frame, region.storage, plan);
                if (!plan.valid) lastComplete = now;
                copies.pixels += update.pixels;
                copies.redraw |= update.redraw;
                return update.pixels != 0;
            });
        }
        if (!cache.get() || cancelled()) continue;
        if (source->lost()) throw winrt::hresult_error(DXGI_ERROR_ACCESS_LOST);
        if (!cache.covers(region.view)) {
            // Switching edges can leave the one cached strip on the other
            // side of a static desktop. Ask the same monitor for a fresh
            // seed without extending this session's cancellation scope.
            cache.clear();
            layer.cancel();
            busySince = lastComplete = 0;
            seedDeadline = GetTickCount64() + 1500;
            source.reset();
            if (cancelled()) return;
            openSource();
            continue;
        }
        seedDeadline = 0;
        if (cancelled()) return;
        // Coalesce equal motion submissions. An unacknowledged command,
        // including a visually equal one, still needs a successful present.
        const e15::g::LayerState target{generation, latest.geometry, {{}, latest.material, latest.params}};
        const auto plan = layer.begin(target, copies, e15::Reason::Idle,
            !presented.load() || latest.params.seq != lastPresented.load());
        if (!plan.draw()) {
            layer.finish(plan.frame, generation, e15::g::nowUs(), e15::g::Outcome::Skipped);
            continue;
        }
        if (!lens.drawDesktop(latest.geometry, latest.material, cache.get(), latest.params, cache.origin())) {
            layer.finish(plan.frame, generation, e15::g::nowUs(), e15::g::Outcome::Busy);
            const auto now = GetTickCount64();
            if (!busySince) busySince = now;
            if (now - busySince >= 1000) throw winrt::hresult_error(DXGI_ERROR_WAIT_TIMEOUT);
            continue;
        }
        busySince = 0;
        if (source->lost()) throw winrt::hresult_error(DXGI_ERROR_ACCESS_LOST);
        if (cancelled()) return;
        // Only a successful, non-busy present may acknowledge a command. Further
        // frames for the same command (motion or desktop updates) need no receipt.
        layer.finish(plan.frame, generation, e15::g::nowUs(), e15::g::Outcome::Submitted);
        const auto previous = lastPresented.exchange(latest.params.seq);
        const bool first = !presented.exchange(true);
        if ((first || previous != latest.params.seq) && !cancelled() && !source->lost())
            PostMessageW(input, changed, epoch, 0);
    }
}

} // namespace vitra
