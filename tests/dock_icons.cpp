// Exercise the production queue without asking other windows for their icons.
#include "icons.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <stdexcept>

namespace {
using namespace vitra::dock;
using namespace std::chrono_literals;

void require(bool ok, const char* reason)
{
    if (!ok) throw std::runtime_error(reason);
}

// Release each decode separately so the UI must observe a stale result
// before the replacement can possibly finish.
std::mutex lock;
std::condition_variable resumed;
unsigned permitted{};
std::atomic<unsigned> calls{}, attempts{};
std::atomic<bool> invalid{};
std::thread::id ui;
struct Request {
    uint64_t app, token;
    int size;
};
constexpr Request expected[]{{256, 1, 48}, {256, 1, 96}, {256, 2, 96}, {258, 3, 96}, {258, 3, 96}};

void release(unsigned n)
{
    {
        std::lock_guard guard(lock);
        permitted = n;
    }
    resumed.notify_all();
}

struct Unblock {
    ~Unblock() { release(ARRAYSIZE(expected)); }
};

atrium::IconImage load(const IconSource& source, int size)
{
    const unsigned ticket = ++calls;
    if (std::this_thread::get_id() == ui || size <= 0 || size > 256) {
        invalid = true;
        return {};
    }
    if (ticket <= ARRAYSIZE(expected)) {
        const auto& job = expected[ticket - 1];
        if (source.app != job.app || source.token != job.token || size != job.size) invalid = true;
        std::unique_lock guard(lock);
        if (!resumed.wait_for(guard, 5s, [&] { return ticket <= permitted; })) {
            invalid = true;
            return {};
        }
    }
    if (source.app == 259 && ++attempts == 1) return {};
    if (source.app == 261) throw std::runtime_error("simulated extraction failure");
    if (source.app == 262 && source.token < 12) return {};
    std::vector<std::uint8_t> pixels(size_t(size) * size * 4, 255);
    pixels.front() = std::uint8_t(source.token);
    if (source.app == 260) pixels.push_back(0); // Legal to IconImage, beyond the cache budget.
    return atrium::IconImage::FromBgra(size, size, std::move(pixels));
}

// The cache uses the supplied clock for backoff. Wall time only bounds
// synchronization failures and never determines whether a retry is due.
void poll(IconCache& cache, std::span<const IconSource> sources, int size, ULONGLONG now,
          unsigned blocked = 0)
{
    const auto deadline = std::chrono::steady_clock::now() + 4s;
    for (;;) {
        cache.update(sources, size, now);
        require(!invalid, "wrong job, invalid size, UI decode or blocked worker");
        if (blocked) {
            require(cache.busy() && cache.bytes() == 0 && cache.find(256).Empty() &&
                    cache.find(257).Empty() && cache.find(258).Empty(), "stale pixels became visible");
            if (calls == blocked) return;
        } else if (!cache.busy()) return;
        require(std::chrono::steady_clock::now() < deadline, "icon queue did not advance");
        std::this_thread::sleep_for(1ms);
    }
}

void run()
{
    ui = std::this_thread::get_id();
    IconCache cache(load);
    cache.start(nullptr);
    Unblock guard; // Release a blocked loader before the cache joins it on failure.
    const std::array initial{IconSource{256, 1, nullptr, 0}};
    const std::array queued{initial.front(), IconSource{257, 9, nullptr, 0}};
    const std::array replaced{IconSource{256, 2, nullptr, 0}};
    const std::array visible{IconSource{258, 3, nullptr, 0}};
    poll(cache, initial, 48, 100, 1);
    cache.update(queued, 96, 101);
    cache.update(initial, 96, 102); // Remove a pending icon and change DPI in flight.
    release(1);
    poll(cache, initial, 96, 103, 2);
    cache.update(replaced, 96, 104); // Same app and size, new window token.
    release(2);
    poll(cache, replaced, 96, 105, 3);
    cache.update(visible, 96, 106); // Switch pages during the third decode.
    release(3);
    poll(cache, visible, 96, 107, 4);
    cache.update({}, 96, 108);
    cache.update(visible, 96, 109); // Same key returns before its old job completes.
    release(4);
    poll(cache, visible, 96, 110, 5);
    release(5);
    poll(cache, visible, 96, 111);
    {
        const auto image = cache.find(258);
        require(!image.Empty() && image.width == 96 && image.height == 96 && image.Bytes()[0] == 3 &&
                cache.bytes() == 96 * 96 * 4, "current image or byte count");
        for (unsigned frame = 0; frame < 20; ++frame) {
            cache.update(visible, 96, 112 + frame);
            require(!cache.busy() && calls == 5 && cache.find(258).pixels == image.pixels,
                    "cache hit queued another decode or copied pixels");
        }
    }
    poll(cache, {}, 96, 200);
    require(cache.bytes() == 0 && cache.find(258).Empty(), "retired image was not pruned");

    const std::array retry{IconSource{259, 4, nullptr, 0}};
    poll(cache, retry, 64, 10000);
    require(attempts == 1 && cache.find(259).Empty() && !cache.bytes(), "failed decode cached pixels");
    poll(cache, retry, 64, 11999);
    require(attempts == 1 && cache.find(259).Empty(), "retried before two seconds");
    poll(cache, retry, 64, 12000);
    require(attempts == 2 && !cache.find(259).Empty() && cache.bytes() == 64 * 64 * 4,
            "retry did not recover after two seconds");

    const std::array broken{IconSource{260, 5, nullptr, 0}, IconSource{261, 6, nullptr, 0}};
    poll(cache, broken, 256, 12500);
    require(cache.bytes() == 0 && calls == 9, "oversized or failed extraction was accepted");

    std::vector<IconSource> page;
    for (unsigned i = 0; i < 45; ++i) page.push_back({300 + i, 10 + i, nullptr, 0});
    const unsigned before = calls;
    poll(cache, page, 512, 13000);
    constexpr size_t bytes = 256 * 256 * 4;
    require(cache.bytes() == 40 * bytes && calls == before + 40 && !cache.find(339).Empty() &&
            cache.find(340).Empty(), "page or pixel limits, byte accounting or duplicate work");
    page.resize(1);
    poll(cache, page, 256, 14000);
    require(cache.bytes() == bytes && !cache.find(300).Empty() && cache.find(339).Empty() &&
            calls == before + 40, "pruning discarded a visible item or retained stale bytes");
    const auto retained = cache.find(300).pixels;
    cache.suspend();
    poll(cache, page, 256, 14500);
    require(cache.find(300).pixels == retained && calls == before + 40,
            "retract and reveal decoded an unchanged icon");
    poll(cache, {}, 256, 15000);
    require(!cache.busy() && cache.bytes() == 0, "empty page did not release its cache");

    const std::array group{IconSource{262, 10, nullptr, 0}, IconSource{262, 11, nullptr, 0},
                           IconSource{262, 12, nullptr, 0}, IconSource{262, 13, nullptr, 0}};
    const unsigned baseline = calls;
    poll(cache, group, 64, 16000);
    const auto image = cache.find(262);
    require(!image.Empty() && image.Bytes()[0] == 12 && cache.bytes() == 64 * 64 * 4 &&
            calls == baseline + 3, "group did not fall back to its first usable window");
    poll(cache, group, 64, 50000);
    require(calls == baseline + 3 && cache.find(262).pixels == image.pixels,
            "a recovered retry budget displaced a valid group icon");
    const std::array survivors{group[0], group[1], group[3]};
    poll(cache, survivors, 64, 50001);
    const auto replacement = cache.find(262);
    require(!replacement.Empty() && replacement.Bytes()[0] == 13 &&
            cache.bytes() == 64 * 64 * 4 && calls == baseline + 6,
            "closing the selected window did not retire its pixels and fall back");

    std::vector<IconSource> unavailable;
    for (unsigned i = 0; i < 50; ++i) unavailable.push_back({261, 100 + i, nullptr, 0});
    unavailable.push_back({263, 200, nullptr, 0});
    const unsigned probes = calls;
    poll(cache, unavailable, 64, 51000);
    poll(cache, unavailable, 64, 52999);
    require(calls == probes + IconCache::sourcesPerApp + 1 && cache.find(261).Empty() &&
            !cache.find(263).Empty(), "failed sources escaped backoff or starved another app");
    poll(cache, unavailable, 64, 53000);
    require(calls == probes + 2 * IconCache::sourcesPerApp + 1 && cache.bytes() == 64 * 64 * 4,
            "failed group retry exceeded its budget or duplicated a live icon");
    cache.stop();
}
} // namespace

int main()
{
    try {
        run();
        std::puts("Dock icon queue, stale results, DPI, shared pixels, retry and pruning passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Dock icons: %s\n", error.what());
        return 1;
    }
}
