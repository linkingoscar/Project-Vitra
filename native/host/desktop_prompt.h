#pragma once

#include <windows.h>
#include <string>

namespace vitra {
// Production asks the user. The test host links a scripted answer with its synthetic source.
bool confirmCapture(HWND input);
std::wstring pickProgram(HWND input);
bool confirmPin(HWND input, const std::wstring& review);
} // namespace vitra
