#pragma once

#include <windows.h>

namespace vitra {

// Draw the rounded input window in its opaque state. All dimensions are pixels.
void paintDesktopSolid(HDC dc, int width, int height, float scale, int radius,
                       const wchar_t* status, bool available);

} // namespace vitra
