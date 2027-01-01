#pragma once

// Included only by tests/synthetic_monitor.cpp. The pair uses the real
// inherited channel. Properties expose counters, never acknowledgement state
// used by the coordinator, frame contents or window identities.
#include "display_probe.h"
#include "../dock/profile_directory.h"
#include "../../tests/e13/r/display_replay.h"

namespace vitra {
namespace {
HWND displayProbeOwner()
{
    const auto& selector = dock::displaySelector();
    const auto owner = reinterpret_cast<HWND>(selector.owner);
    if (!selector.key || !selector.group || !owner ||
        UINT_PTR(GetPropW(owner, L"Vitra.DisplayGroup")) != selector.group) return nullptr;
    return owner;
}

void displayProbeValue(HWND panel, const wchar_t* name, UINT_PTR value)
{
    if (value) SetPropW(panel, name, reinterpret_cast<HANDLE>(value));
    else RemovePropW(panel, name);
}
} // namespace

LONG scriptedReceipt(HWND, LONG request)
{
    // Delay only the receipt. Never alter the request, cancellation event,
    // channel or join. Reissue a previously observed, strictly older round.
    const auto owner = displayProbeOwner();
    if (!owner) return request;
    const dock::display_replay::Timeline timeline{owner};
    if (!timeline.holdingReceipt()) return request;
    const auto old = timeline.injected();
    return old > 0 && old < request ? old : 0;
}

void observePresentation(HWND input, UINT_PTR epoch, bool live, bool joined, LONG request, LONG receipt,
                         unsigned ready, unsigned stopped, unsigned total)
{
    if (dock::displayKey()) {
        if (const auto owner = displayProbeOwner()) {
            const auto round = request > 0 ? UINT_PTR(request) : 0;
            displayProbeValue(owner, L"TestSatelliteRound", round);
            displayProbeValue(owner, L"TestStaleReceipt", receipt && receipt != request ? round : 0);
        }
        return;
    }
    static thread_local UINT_PTR poll{};
    displayProbeValue(input, L"TestCaptureEpoch", epoch);
    displayProbeValue(input, L"TestLiveEpoch", live ? epoch : 0);
    displayProbeValue(input, L"TestJoined", joined ? epoch : 0);
    displayProbeValue(input, L"TestSatelliteReady", ready);
    displayProbeValue(input, L"TestPresentationStopped", stopped);
    displayProbeValue(input, L"TestPresentationTotal", total);
    displayProbeValue(input, L"TestPresentationPoll", ++poll);
}

void observeStaleFrame(HWND input, UINT_PTR stale)
{
    if (!dock::displayKey()) displayProbeValue(input, L"TestOldFrameRejected", stale);
}
} // namespace vitra
