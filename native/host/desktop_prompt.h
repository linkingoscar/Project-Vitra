#pragma once

#include <windows.h>
#include <cstdint>
#include <string>

namespace vitra {
// Production asks the user. The test host links a scripted answer with its synthetic source.
enum class CaptureGrant { Denied, Once, Reveal, Session };
CaptureGrant confirmCapture(HWND input);
std::wstring pickProgram(HWND input, bool icon = false);
bool confirmIcon(HWND input, HICON image, const std::wstring& name, const std::wstring& path);
bool confirmPin(HWND input, const std::wstring& review);
// The repair fixture drives the same default-No dialog as the product.
inline bool reviewBinding(HWND input, const std::wstring& review, const wchar_t* title)
{
    return MessageBoxW(input, review.c_str(), title,
                       MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION | MB_TOPMOST) == IDYES;
}
enum class BindingOutcome : UINT_PTR { Cancelled = 1, Stale, Saved, Failed, Selected, Checking, Reviewing, Choosing };
void observeBinding(HWND input, BindingOutcome outcome);
// Synthetic tests can exercise edge reveal without moving the system cursor.
bool dockPointer(HWND input, POINT& point);
bool scriptedDockMotion(HWND input);
bool scriptedFullscreen(HWND input);
bool scriptedMaximized(HWND input);
void observeDockFrame(HWND input, bool dragging);
void observeMaterial(HWND input, float transparency);
void observeStyle(HWND input, uint32_t iconDip);
void observeSavedVisibility(HWND input, uint32_t mode);
// No-op in the product. The synthetic build signals when a test tile is ready.
void observeDock(HWND input, uint64_t firstApp, uint32_t windows, bool active, uint64_t cycleToken);
enum class PreviewStep { Behavior, Hit, Arm, Leave, Cancel, Timer, Scan, Snapshot, Shown };
void observePreview(HWND input, PreviewStep step, INT_PTR value);
} // namespace vitra
