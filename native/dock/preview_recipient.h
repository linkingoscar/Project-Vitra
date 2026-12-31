#pragma once

#include "catalog.h"
#include <dwmapi.h>

namespace vitra::dock {

// The preview describes exactly one receiver. Never redirect a selection
// made on an enabled owner to a modeless popup that subsequently appeared.
inline HWND previewRecipient(const IconSource& source)
{
    const auto owner = source.hwnd;
    DWORD pid{};
    if (!owner || !source.pid || !GetWindowThreadProcessId(owner, &pid) || pid != source.pid ||
        GetAncestor(owner, GA_ROOT) != owner || !IsWindowVisible(owner)) return nullptr;
    if (IsWindowEnabled(owner)) return owner;
    for (const auto child : {GetWindow(owner, GW_ENABLEDPOPUP), GetLastActivePopup(owner)}) {
        DWORD cloaked{};
        if (child && child != owner && GetWindowThreadProcessId(child, &pid) && pid == source.pid &&
            GetAncestor(child, GA_ROOTOWNER) == owner && IsWindowVisible(child) && IsWindowEnabled(child) &&
            SUCCEEDED(DwmGetWindowAttribute(child, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && !cloaked)
            return child;
    }
    return nullptr;
}

} // namespace vitra::dock
