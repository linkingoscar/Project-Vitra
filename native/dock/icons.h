#pragma once

#include "catalog.h"
#include "shell/app_icon_cache.h"

#include <condition_variable>
#include <mutex>
#include <span>
#include <thread>

namespace vitra::dock {

// Decode once at the largest hover size. The caller keeps ownership of icon.
atrium::IconImage decodeIcon(HICON icon, int pixels);
atrium::IconImage loadIconPixels(const IconSource& source, int pixels);

// The STA owns the Atrium cache and queue. Only one request and one immutable
// result can cross the worker boundary. Never send an HICON or a pixel pointer
// in a window message, or hold the synchronization lock during extraction.
class IconCache {
public:
    using Loader = atrium::IconImage (*)(const IconSource&, int);
    static constexpr UINT ready = WM_APP + 36;
    // Bound failed probes per group, independently of the 40 visible tiles.
    static constexpr size_t sourcesPerApp = 4;
    explicit IconCache(Loader loader = loadIconPixels) : load(loader) {}
    ~IconCache() { stop(); }
    void start(HWND recipient);
    void suspend();
    void stop();
    void update(std::span<const IconSource> sources, int pixels, ULONGLONG now);
    atrium::IconImage find(uint64_t app) const;
    bool busy() const { return cache.activeJob.has_value() || cache.HasWork(); }
    size_t bytes() const { return cache.cacheBytes; }

private:
    struct Job {
        IconSource source;
        int size;
    };
    atrium::AppIconCache cache;
    std::map<atrium::IconKey, IconSource> visible;
    bool obsolete{};
    const Loader load;
    std::mutex lock;
    std::condition_variable wake;
    std::thread worker;
    bool stopping{};
    std::optional<Job> pending;
    std::optional<atrium::IconImage> completed;
    void run(HWND recipient);
    void collect(ULONGLONG now);
};

} // namespace vitra::dock
