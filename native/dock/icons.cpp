#include "icons.h"
#include "app_index.h"
#include <objbase.h>

#include <cstring>
#include <utility>

namespace vitra::dock {
namespace {
constexpr int maxPixels = 256;
constexpr size_t maxSlots = 40; // At most 10 MiB of visible, premultiplied BGRA.

bool sameOwner(const IconSource& source)
{
    DWORD pid{};
    return source.hwnd && source.pid && GetWindowThreadProcessId(source.hwnd, &pid) && pid == source.pid;
}
} // namespace

atrium::IconImage decodeIcon(HICON icon, int size)
{
    if (!icon || size <= 0 || size > maxPixels) return {};
    // Drawing against black and white preserves classic masks and alpha icons.
    // Allocate before creating GDI objects so allocation failure cannot leak them.
    std::vector<BYTE> black(size_t(size) * size * 4);
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), size, -size, 1, 32, BI_RGB};
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return {};
    void* pixels{};
    auto bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    auto old = bitmap ? SelectObject(dc, bitmap) : nullptr;
    const auto draw = [&](int background) {
        std::memset(pixels, background, black.size());
        const auto ok = DrawIconEx(dc, 0, 0, icon, size, size, 0, nullptr, DI_NORMAL);
        GdiFlush();
        return ok != FALSE;
    };
    bool ok = old && pixels && draw(0);
    if (ok) {
        std::memcpy(black.data(), pixels, black.size());
        ok = draw(255);
    }
    if (ok) {
        const auto* white = static_cast<const BYTE*>(pixels);
        for (size_t i = 0; i < black.size(); i += 4) {
            int coverage = 255 - (int(white[i]) - black[i]);
            black[i + 3] = BYTE(std::clamp(coverage, 0, 255));
        }
    }
    if (old) SelectObject(dc, old);
    if (bitmap) DeleteObject(bitmap);
    DeleteDC(dc);
    if (!ok) return {};
    return atrium::IconImage::FromBgra(size, size, std::move(black));
}

atrium::IconImage loadIconPixels(const IconSource& source, int size)
{
    if (size <= 0 || size > maxPixels) return {};
    if (!source.file.empty() && source.app >= 16 && source.app <= 55)
        return fileIcon(source.file, size);
    if (!sameOwner(source)) return {};
    DWORD_PTR value{};
    SendMessageTimeoutW(source.hwnd, WM_GETICON, ICON_BIG, 0,
        SMTO_ABORTIFHUNG | SMTO_BLOCK | SMTO_ERRORONEXIT, 30, &value);
    if (!value) value = GetClassLongPtrW(source.hwnd, GCLP_HICON);
    if (!value) value = GetClassLongPtrW(source.hwnd, GCLP_HICONSM);
    if (!value || !sameOwner(source)) return {};
    // The source owns the result of WM_GETICON. Only our copy may be destroyed.
    struct Copy {
        HICON handle;
        ~Copy() { if (handle) DestroyIcon(handle); }
    } copy{static_cast<HICON>(CopyImage(reinterpret_cast<HICON>(value), IMAGE_ICON, size, size, 0))};
    auto image = decodeIcon(copy.handle, size);
    if (!sameOwner(source)) return {};
    return image;
}

void IconCache::start(HWND recipient)
{
    if (worker.joinable()) return;
    stopping = false;
    worker = std::thread([this, recipient] { run(recipient); });
}

void IconCache::stop()
{
    if (worker.joinable()) {
        {
            std::lock_guard guard(lock);
            stopping = true;
        }
        wake.notify_one();
        worker.join();
    }
    pending.reset();
    completed.reset();
    obsolete = false;
    visible.clear();
    cache.Clear();
}

void IconCache::run(HWND recipient)
{
    struct Apartment {
        HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        ~Apartment() { if (SUCCEEDED(result)) CoUninitialize(); }
    } apartment;
    for (;;) {
        std::unique_lock guard(lock);
        wake.wait(guard, [&] { return stopping || pending; });
        if (stopping) return;
        auto job = std::move(*pending);
        pending.reset();
        guard.unlock();
        atrium::IconImage image;
        try { image = load(job.source, job.size); }
        catch (...) { /* A failed extraction leaves the fallback tile usable. */ }
        guard.lock();
        if (stopping) return;
        completed = std::move(image);
        guard.unlock();
        // A dropped notification is recovered by the normal inventory refresh.
        if (recipient) PostMessageW(recipient, ready, 0, 0);
    }
}

void IconCache::collect(ULONGLONG now)
{
    if (!cache.activeJob) return;
    std::optional<atrium::IconImage> result;
    {
        std::lock_guard guard(lock);
        result.swap(completed);
    }
    if (!result) return;
    const auto key = std::move(*cache.activeJob);
    cache.activeJob.reset();
    if (std::exchange(obsolete, false)) return;
    const int side = key.second;
    if (result->width == side && result->height == side &&
        result->ByteSize() == size_t(side) * side * 4) {
        cache.InsertIcon(key, std::move(*result));
    } else {
        auto& failed = cache.failed[key];
        ++failed.attempts;
        failed.time = now;
    }
}

void IconCache::suspend()
{
    // The STA dispatches only one decode at a time. Retain bounded warm pixels
    // and retry deadlines. The next update revalidates the in-flight key.
    for (auto& queue : cache.jobs) queue.clear();
    cache.queuedTier.clear();
}

void IconCache::update(std::span<const IconSource> sources, int pixels, ULONGLONG now)
{
    const int size = std::clamp(pixels, 1, maxPixels);
    std::vector<atrium::IconKey> keys;
    std::map<uint64_t, size_t> groups;
    visible.clear();
    for (const auto& source : sources) {
        const bool builtin = source.app >= 1 && source.app <= 8 && source.style == IconSource::Style::Pack;
        if (!source.token || (!builtin && source.app < 256 && (source.app < 16 || source.app > 55))) continue;
        if (groups.size() == maxSlots && !groups.contains(source.app)) continue;
        auto& count = groups[source.app];
        if (count == sourcesPerApp) continue;
        atrium::IconKey key{std::to_wstring(source.app) + L"/" + std::to_wstring(source.token), size};
        if (source.style != IconSource::Style::Application)
            key.first += L"/" + std::to_wstring(int(source.style)) + L"/" + std::to_wstring(source.revision);
        if (visible.emplace(key, source).second) {
            ++count;
            keys.push_back(std::move(key));
        }
    }
    if (cache.SetVisible(0, keys)) {
        // Cancel pending work on a page, scale or identity change. Even if a
        // previous key becomes visible again, discard its in-flight result.
        suspend();
        if (cache.activeJob && !visible.contains(*cache.activeJob)) obsolete = true;
    }
    collect(now);
    cache.Prune(true, true, [](const auto&) { return false; });
    if (!worker.joinable()) return;
    // Keep a successful or pending source even after an older window's
    // backoff expires. At most one image or job belongs to each app.
    std::set<uint64_t> covered;
    for (const auto& [key, source] : visible) {
        if (cache.icons.contains(key) || cache.IsRequested(key)) covered.insert(source.app);
    }
    for (const auto& key : keys) {
        const auto app = visible.at(key).app;
        if (covered.contains(app)) continue;
        auto fail = cache.failed.find(key);
        if (fail != cache.failed.end() && fail->second.attempts >= 3 && now - fail->second.time >= 30000)
            cache.failed.erase(fail);
        // A failed key is cooling down. Try the next window in token order.
        if (cache.QueueIcon(key, atrium::IconJobTier::Visible, now)) covered.insert(app);
    }
    atrium::IconKey next;
    if (cache.activeJob || !cache.PopNextJob(next)) return;
    {
        std::lock_guard guard(lock);
        pending = Job{visible.at(next), next.second};
    }
    wake.notify_one();
}

atrium::IconImage IconCache::find(uint64_t app) const
{
    for (const auto& [key, source] : visible) {
        if (source.app != app) continue;
        const auto found = cache.icons.find(key);
        if (found != cache.icons.end()) return found->second.image;
    }
    return {};
}

} // namespace vitra::dock
