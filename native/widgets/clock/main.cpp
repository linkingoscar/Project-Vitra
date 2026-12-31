#include "clock.h"

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int show)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    wchar_t local[32768]{};
    const auto length = GetEnvironmentVariableW(L"LOCALAPPDATA", local, ARRAYSIZE(local));
    std::filesystem::path directory;
    if (length && length < ARRAYSIZE(local)) directory = local;
    vitra::clock_sample::Clock clock(directory);
    const auto window = clock.open();
    if (!window) return 1;
    ShowWindow(window, show);
    MSG message{};
    while (IsWindow(window)) {
        const auto result = GetMessageW(&message, nullptr, 0, 0);
        if (result < 0) return 1;
        if (!result) break;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (!clock.saved()) {
        MessageBoxW(nullptr, L"无法保存时钟位置。下次启动将使用上次保存的位置或默认位置。",
                    L"琉境时钟", MB_OK | MB_ICONWARNING);
    }
    return 0;
}
