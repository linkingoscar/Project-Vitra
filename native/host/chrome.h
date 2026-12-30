#pragma once

#include <windows.h>

namespace vitra {

inline constexpr int buttonCount = 4;
const wchar_t* buttonName(int index);
RECT buttonRect(int index, int w, int h, float scale);
void paintChrome(HDC dc, int w, int h, float scale, bool fallback);
void paintButton(HDC dc, RECT bounds, int index, int selected, float scale, bool pressed, bool focused);
void paintSolid(HDC dc, RECT panel, int radius, float scale);

} // namespace vitra
