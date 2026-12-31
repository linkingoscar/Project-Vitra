#pragma once
#include "catalog.h"

#include <algorithm>
#include <span>

namespace vitra::dock {

// Owned on the UI thread for one popup only. A caption is display data.
// A missing thumbnail must not remove a title or renumber the other targets.
struct PreviewTarget {
    Window window;
    std::optional<IconSource> source;
};

struct PreviewSnapshot {
    uint64_t session{}, app{};
    std::vector<PreviewTarget> targets;

    bool accepts(uint64_t opened, uint64_t token, const std::optional<IconSource>& current) const
    {
        if (!session || opened != session || !current || current->app != app ||
            current->token != token || !current->hwnd || !current->pid) return false;
        const auto it = std::lower_bound(targets.begin(), targets.end(), token,
            [](const PreviewTarget& item, uint64_t key) { return item.window.token < key; });
        return it != targets.end() && it->window.token == token && it->source &&
               current->hwnd == it->source->hwnd && current->pid == it->source->pid;
    }
};

// The Rust inventory is bounded and has no captions. Build from the native
// list in token order, independently of changing foreground/Z order. Never
// interpret a pinned file's icon generation as a window token.
inline PreviewSnapshot previewSnapshot(uint64_t session, uint64_t app, std::span<const Window> windows,
                                       std::span<const IconSource> sources)
{
    if (!session || !app) return {};
    PreviewSnapshot result{session, app};
    auto& targets = result.targets;
    for (const auto& window : windows)
        if (window.app == app && window.token) targets.push_back({window, std::nullopt});
    std::sort(targets.begin(), targets.end(), [](const auto& a, const auto& b) {
        return a.window.token < b.window.token;
    });
    if (std::adjacent_find(targets.begin(), targets.end(), [](const auto& a, const auto& b) {
        return a.window.token == b.window.token;
    }) != targets.end()) return {};
    for (const auto& source : sources) {
        if (!source.hwnd || !source.pid || source.app != app) continue;
        const auto it = std::lower_bound(targets.begin(), targets.end(), source.token,
            [](const PreviewTarget& item, uint64_t key) { return item.window.token < key; });
        if (it == targets.end() || it->window.token != source.token) continue;
        if (it->source) return {}; // Ambiguous identity. Keep the title menu available.
        it->source = source;
    }
    return result;
}
} // namespace vitra::dock
