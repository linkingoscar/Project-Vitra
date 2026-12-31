#include "displays.h"
#include "profile_directory.h"
#include <cstdio>

int main()
{
    using namespace vitra::dock;
    const auto a = reinterpret_cast<HMONITOR>(UINT_PTR(1));
    const auto b = reinterpret_cast<HMONITOR>(UINT_PTR(2));
    const auto replug = reinterpret_cast<HMONITOR>(UINT_PTR(3));
    const std::vector<Screen> changed{{b, 200, true}, {a, 100, false}};
    if (displayKey() || resolveScreen(changed, 0, 0) != b ||
        resolveScreen(changed, 100, 0) != a || resolveScreen(changed, 100, 200) != b ||
        resolveScreen({{b, 200, true}}, 100, 0) != b || resolveScreen({{b, 200, true}}, 0, 100) ||
        resolveScreen({{replug, 100, false}, {b, 200, true}}, 100, 0) != replug ||
        resolveScreen({}, 100, 0) || resolveScreen({}, 0, 200)) return 1;
    std::puts("Dock display profiles: primary change, unplug, no satellite retargeting and reconnect passed");
    return 0;
}
