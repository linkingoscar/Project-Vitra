#include "trace.h"
#include <cstdio>
#include <cstdlib>
#include <new>

// Confined to this test executable. Count allocations in the steady-state
// 32-tile motion loop, not label construction, WARP or the report.
static thread_local bool counting;
static thread_local size_t allocations;

void* operator new(size_t n)
{
    if (counting) ++allocations;
    if (auto p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }

namespace {
using namespace perf;

void run(Tier tier, int round, std::ostream& out)
{
    auto art = pins();
    art.focused = 2;
    const auto count = tier.size();
    const auto start = Clock::now();
    int previews{};
    for (int step = 1; step <= count; ++step) {
        advance(art, tier, step, step == 1);
        check(art.hovered >= 0 && art.hovered < 8, "pointer escaped pin row");
        if (art.pressed == 0 && art.hovered > 0) {
            // Bar::draw temporarily rotates the preview before restoring it.
            auto first = art.tiles.begin(), end = first + art.hovered + 1;
            std::rotate(first, first + 1, end);
            check((end - 1)->app == 1, "preview lost dragged pin");
            std::rotate(first, end - 1, end);
            ++previews;
        }
    }
    check(position(tier, count) == 0 && art.hovered == 0 && art.pressed == 0 && previews,
          "incomplete drag");
    layout::setPressed(art, -1, false);
    art.hovered = -1;
    layout::advance(art, tier.scale, std::nullopt, tier.period(), false, true);
    const auto elapsed = Ms(Clock::now() - start).count();
    check(art.pressed == -1 && art.released == -1 && art.focused == 2, "cancel changed focus or press");
    for (size_t i = 0; i < art.tiles.size(); ++i)
        check(art.tiles[i].app == i + 1, "cancel committed reorder");
    out << tier.name << ',' << tier.width << ',' << tier.height << ',' << tier.scale << ','
        << tier.hz << ',' << round << ',' << count << ',' << elapsed << '\n';
    std::printf("input/v1 %s round=%d virtual=60s points=%d elapsed_ms=%.3f\n",
                tier.name, round, count, elapsed);
}

void stress()
{
    Art art;
    art.tiles.resize(32);
    Tier t{"stress", 3840, 2160, 160, 1};
    advance(art, t, 0, true);
    allocations = 0;
    counting = true;
    for (int i = 1; i <= 1000; ++i) advance(art, t, i, false);
    counting = false;
    check(!allocations && art.row.tiles().size() == 32, "allocation or truncation in hover loop");
    std::puts("32 icons / 1000 hover steps: zero scalar new calls");
}
}

int main() try
{
    auto out = perf::csv("input.csv", "tier,width,height,scale,hz,round,points,wall_ms");
    for (auto t : perf::tiers)
        for (int round = 1; round <= 3; ++round) run(t, round, out);
    out.close();
    stress();
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "trace: %s\n", e.what());
    return 1;
}
