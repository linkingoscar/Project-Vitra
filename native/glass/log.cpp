#include "log.h"

#include <cstdarg>
#include <cstdio>
#include <cwchar>

namespace atrium {

// Offscreen tests only need diagnostics in the CI console.
void Log(const wchar_t* format, ...)
{
    std::va_list args;
    va_start(args, format);
    std::vfwprintf(stderr, format, args);
    va_end(args);
    std::fputwc(L'\n', stderr);
}

bool FlushLog(unsigned long) { return std::fflush(stderr) == 0; }
void ShutdownLog() {}

} // namespace atrium
