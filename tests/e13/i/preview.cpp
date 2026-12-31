#include "preview_snapshot.h"

#include <cstdio>
#include <stdexcept>

namespace {
using namespace vitra::dock;
void require(bool value, const char* why)
{
    if (!value) throw std::runtime_error(why);
}

void check(size_t count)
{
    constexpr uint64_t app = 302, session = 9, first = 1ull << 40;
    std::vector<Window> windows{{app + 1, 5, L"Other", L"Same title", false}};
    std::vector<IconSource> sources{{app, first, nullptr, 0, L"pinned.exe"}};
    for (size_t i = 0; i < count; ++i) {
        windows.push_back({app, first + i, L"App", L"Same title", i == count - 1});
        sources.push_back({app, first + i, reinterpret_cast<HWND>(UINT_PTR(99 + i)), 19});
    }
    std::reverse(windows.begin(), windows.end());
    const auto view = previewSnapshot(session, app, windows, sources);
    require(view.targets.size() == count && view.targets.back().window.active, "lost active item");
    for (size_t i = 0; i < count; ++i) {
        const auto& item = view.targets[i];
        require(item.window.token == first + i && item.source &&
                view.accepts(session, first + i, sources[i + 1]), "wrong source after reordering");
    }
    if (count < 5) return;
    auto replaced = sources[5];
    const auto fifth = replaced.token;
    require(!view.accepts(session - 1, fifth, replaced) && !view.accepts(session, fifth, std::nullopt),
            "accepted expired session or closed target");
    replaced.app++;
    require(!view.accepts(session, fifth, replaced), "accepted regrouped target");
    replaced = sources[5];
    replaced.pid++;
    require(!view.accepts(session, fifth, replaced), "accepted replacement process");
    replaced = sources[5];
    replaced.hwnd = sources[4].hwnd;
    require(!view.accepts(session, fifth, replaced), "accepted replacement window");
    sources[5].hwnd = nullptr;
    windows[count - 5].title = L"Renamed";
    const auto next = previewSnapshot(session + 1, app, windows, sources);
    require(next.targets.size() == count && next.targets[4].window.title == L"Renamed" &&
            !next.targets[4].source && view.targets[4].window.title == L"Same title",
            "unavailable source lost its caption or changed the previous view");
    sources.push_back(sources[1]);
    require(!previewSnapshot(session, app, windows, sources).session, "ambiguous source accepted");
    sources.pop_back();
    windows.push_back(windows.front());
    require(!previewSnapshot(session, app, windows, sources).session, "ambiguous token accepted");
}
}

int main()
{
    try {
        for (size_t count : {1, 4, 5, 12, 32, 160}) check(count);
        std::puts("E13 preview: complete native groups, stable titles, session and identity checks passed");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "E13 preview: %s\n", e.what());
        return 1;
    }
}
