#pragma once
#include "../dock/displays.h"
#include "../dock/tray.h"

namespace vitra {
// Only the synthetic host links a screen source. Preflight and the live
// coordinator must see the same routes, including in satellite processes.
dock::Displays::Screens scriptedDisplays();
int desktopRuntime(); // disabled / synthetic surfaces / production
dock::Tray::Notify scriptedTray();
void scriptedDisplayPanel(HWND input);
LONG scriptedReceipt(HWND input, LONG request);
void observePresentation(HWND input, UINT_PTR epoch, bool live, bool joined, LONG request, LONG receipt,
                         unsigned ready, unsigned stopped, unsigned total);
void observeStaleFrame(HWND input, UINT_PTR stale);
enum class ActivationResult : UINT_PTR { Focus = 1, Protected, Expired, Fullscreen, Busy, Ready, Received };
void observeActivation(HWND input, ActivationResult result);
} // namespace vitra
