#pragma once

// Linked only by synthetic_monitor.cpp. Measure actual successful animation
// submissions on the child UI thread. Never infer frames from timer ticks.
#include <windows.h>
#include <algorithm>
#include <array>

namespace vitra {

bool scriptedDockMotion(HWND input)
{
    return GetPropW(input, L"TestPerfEnabled") != nullptr;
}

void observeDockFrame(HWND input, bool dragging)
{
    const auto round = GetPropW(input, L"TestPerfRound");
    if (!round) return;
    LARGE_INTEGER now{}, frequency{};
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);

    // Reuse one fixed buffer across rounds, outside the UI thread's stack.
    // A 60 s round at 160 Hz needs 9,600 entries. Cover up to 1,000 Hz
    // including the observer's three-second grace period.
    static HANDLE current{};
    static std::array<UINT_PTR, 64 * 1024> intervals{};
    static UINT_PTR n{}, drags{}, hovers{}, firstDrag{};
    static UINT_PTR refresh{}, late{};
    static LONGLONG first{}, previous{};
    static bool done{};
    if (round != current) {
        current = round;
        done = false;
        first = now.QuadPart;
        n = drags = hovers = firstDrag = 0;
        refresh = reinterpret_cast<UINT_PTR>(GetPropW(input, L"TestPerfHz"));
        late = 0;
    }
    if (done) return;
    const auto micros = [&](LONGLONG start) {
        return static_cast<UINT_PTR>((now.QuadPart - start) * 1000000 / frequency.QuadPart);
    };
    if (n == intervals.size()) {
        done = true;
        SetPropW(input, L"TestPerfOverflow", current);
        return;
    }
    if (drags || hovers) {
        intervals[n++] = micros(previous);
        // Compare QPC ticks before truncating to microseconds for percentiles.
        if (refresh && double(now.QuadPart - previous) * refresh > frequency.QuadPart) ++late;
    }
    previous = now.QuadPart;
    if (dragging && !drags) firstDrag = n;
    if (dragging) ++drags;
    else ++hovers;
    if (GetPropW(input, L"TestPerfFinish") != current || !n) return;
    done = true;
    // The driver sends hover first and drag second. Exclude the one
    // hand-off interval from the split diagnostics only, not the overall P95.
    const auto split = [&](UINT_PTR start, UINT_PTR end) -> UINT_PTR {
        if (end <= start) return 0;
        auto pos = intervals.begin() + start + (95 * (end - start) - 1) / 100;
        std::nth_element(intervals.begin() + start, pos, intervals.begin() + end);
        return *pos;
    };
    SetPropW(input, L"TestHoverP95", HANDLE(split(0, firstDrag ? firstDrag - 1 : 0)));
    SetPropW(input, L"TestDragP95", HANDLE(split(firstDrag, n)));
    auto p95 = intervals.begin() + (95 * n - 1) / 100;
    std::nth_element(intervals.begin(), p95, intervals.begin() + n);
    const auto publish = [&](const wchar_t* key, UINT_PTR value) {
        return value && SetPropW(input, key, reinterpret_cast<HANDLE>(value));
    };
    if ((!refresh || publish(L"TestPerfLatePlusOne", late + 1)) &&
        publish(L"TestPerfHover", hovers) && publish(L"TestPerfDrag", drags) &&
        publish(L"TestPerfTime", micros(first)) && publish(L"TestPerfP95", *p95)) {
        SetPropW(input, L"TestPerfReady", current);
    }
}

} // namespace vitra
