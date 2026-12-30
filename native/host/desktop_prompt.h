#pragma once

#include <windows.h>

namespace vitra {
// Production asks the user. The test host links a scripted answer with its synthetic source.
bool confirmCapture(HWND input);
} // namespace vitra
