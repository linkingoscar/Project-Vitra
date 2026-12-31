#pragma once

// I0 supplies the unmodified Atrium Desktop launchpad model (8fda9ca,
// native/core/ui/launchpad_model.h, MIT, third-party/atrium-dock/LICENSE).
#include "app_index.h"
#include "atrium/launchpad_model.h"

#include <deque>
#include <functional>
#include <map>
#include <set>
#include <span>

namespace vitra::dock::launcher {

// A patch is relative to the default catalog order. Only custom groups and
// displaced singles have records. Singles never carry cached display names.
struct Placement {
    size_t position;
    atrium::LaunchpadTile tile;
};

class Layout {
    using Tile = atrium::LaunchpadTile;
    using Tiles = std::vector<Tile>;
    using Patch = std::vector<Placement>;
    struct SourceOrder {
        bool operator()(const std::wstring& a, const std::wstring& b) const
        {
            return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
        }
    };
    using Sources = std::set<std::wstring, SourceOrder>;

public:
    // I owns the revision, encoding, size check and atomic write. Return false
    // on conflict or failure. The borrowed patch expires when the call ends.
    using Writer = std::function<bool(std::span<const Placement>)>;
    explicit Layout(Writer writer) : write(std::move(writer)) {}

    const Tiles& tiles() const { return current; }
    bool canUndo() const { return !undoStack.empty(); }

    std::vector<AppEntry> entries(std::optional<size_t> group) const
    {
        std::vector<AppEntry> result;
        if (!group) {
            for (const auto& tile : current) result.push_back({tile.name, tile.id});
        } else if (*group < current.size()) {
            for (const auto& id : current[*group].appIds) {
                const auto app = lookup(id);
                result.push_back({app->name, app->id});
            }
        }
        return result;
    }

    std::wstring newGroupId() const
    {
        Sources used;
        for (const auto& tile : current) if (tile.folder) used.insert(tile.id);
        for (unsigned i = 1; ; ++i) {
            auto id = L"group:" + std::to_wstring(i);
            if (!used.contains(id) && !index.contains(id)) return id;
        }
    }

    // Only use a complete index. Resolve names and casing again, trimming
    // missing members, dissolving singletons and appending new sources once.
    bool refresh(std::span<const AppEntry> apps)
    {
        if (apps.size() > 4096) return false;
        Layout next(write);
        for (const auto& app : apps) {
            if (!validId(app.source)) return false;
            if (next.index.emplace(app.source, next.defaults.size()).second)
                next.defaults.push_back({app.source, app.label});
        }
        Sources present;
        for (const auto& tile : current) {
            if (!tile.folder) {
                if (auto app = next.lookup(tile.id)) {
                    next.current.push_back(*app);
                    present.insert(app->id);
                }
                continue;
            }
            Tile folder{tile.id, tile.name, true};
            for (const auto& id : tile.appIds) {
                if (auto app = next.lookup(id)) {
                    folder.appIds.push_back(app->id);
                    present.insert(app->id);
                }
            }
            if (folder.appIds.size() > 1) next.current.push_back(std::move(folder));
            else if (!folder.appIds.empty()) next.current.push_back(*next.lookup(folder.appIds.front()));
        }
        for (const auto& app : next.defaults)
            if (!present.contains(app.id)) next.current.push_back(app);
        if (!next.valid(next.current)) return false;
        index.swap(next.index);
        defaults.swap(next.defaults);
        current.swap(next.current);
        undoStack.clear(); // never replay an edit against another catalog
        return true;
    }

    // Call after loading the matching catalog and patch version. Reject
    // malformed patches as a whole, including collisions and missing sources.
    bool restore(std::span<const Placement> patch)
    {
        auto rebuilt = expand(patch);
        if (!rebuilt) return false;
        current.swap(*rebuilt);
        undoStack.clear();
        return true;
    }

    bool move(size_t from, size_t to)
    {
        auto next = current;
        return atrium::ReorderTiles(next, from, to) && commit(std::move(next));
    }

    bool merge(size_t from, size_t target, const std::wstring& groupId, const std::wstring& title)
    {
        auto next = current;
        return atrium::MergeIntoFolder(next, from, target, groupId, title) && commit(std::move(next));
    }

    bool rename(size_t group, const std::wstring& title)
    {
        if (group >= current.size() || !current[group].folder || current[group].name == title) return false;
        auto next = current;
        next[group].name = title;
        return commit(std::move(next));
    }

    // 'to' is a final, zero-based root slot, including the slot after the
    // last visible item. Atrium removes the member but does not reinsert it.
    bool extract(size_t group, size_t member, size_t to)
    {
        if (group >= current.size() || member >= current[group].appIds.size() || to > current.size())
            return false;
        const auto app = lookup(current[group].appIds[member]);
        auto next = current;
        if (!app || !atrium::RemoveFromFolder(next, group, member)) return false;
        if (!next[group].folder) next[group] = *lookup(next[group].id);
        next.insert(next.begin() + std::ptrdiff_t(to), *app);
        return commit(std::move(next));
    }

    bool dissolve(size_t group)
    {
        if (group >= current.size() || !current[group].folder) return false;
        auto next = current;
        auto at = next.erase(next.begin() + std::ptrdiff_t(group));
        for (const auto& id : current[group].appIds) at = next.insert(at, *lookup(id)) + 1;
        return commit(std::move(next));
    }

    bool undo()
    {
        if (!canUndo()) return false;
        auto next = expand(undoStack.back());
        if (!next || !write || !write(undoStack.back())) return false;
        current.swap(*next);
        undoStack.pop_back();
        return true;
    }

private:
    Writer write;
    std::map<std::wstring, size_t, SourceOrder> index;
    Tiles defaults, current;
    std::deque<Patch> undoStack;

    static bool validId(const std::wstring& id)
    {
        return !id.empty() && id.size() < 1024 && id.find(L'\0') == std::wstring::npos;
    }

    const Tile* lookup(const std::wstring& id) const
    {
        auto it = index.find(id);
        return it == index.end() ? nullptr : &defaults[it->second];
    }

    bool valid(const Tiles& tiles) const
    {
        Sources seen, groups;
        const auto once = [&](const std::wstring& id) {
            auto app = lookup(id);
            return app && app->id == id && seen.insert(id).second;
        };
        for (const auto& tile : tiles) {
            if (!tile.folder) {
                if (!tile.appIds.empty() || !once(tile.id)) return false;
                continue;
            }
            if (!validId(tile.id) || index.contains(tile.id) || !groups.insert(tile.id).second ||
                tile.appIds.size() < 2 || tile.name.size() > 64 ||
                tile.name.find_first_not_of(L" \t") == std::wstring::npos ||
                tile.name.find_first_of(L"\r\n\0", 0, 3) != std::wstring::npos) return false;
            for (const auto& id : tile.appIds) if (!once(id)) return false;
        }
        return seen.size() == defaults.size();
    }

    // Keep a longest increasing subsequence of default indices implicit.
    // Moving the last app to page one should cost one record, not 2,048.
    Patch diff(const Tiles& tiles) const
    {
        const auto end = tiles.size();
        std::vector<size_t> tails, slots, previous(end, end);
        for (size_t i = 0; i < end; ++i) {
            if (tiles[i].folder) continue;
            const size_t order = index.at(tiles[i].id);
            const auto pos = size_t(std::lower_bound(tails.begin(), tails.end(), order) - tails.begin());
            if (pos) previous[i] = slots[pos - 1];
            if (pos == tails.size()) {
                tails.push_back(order);
                slots.push_back(i);
            } else {
                tails[pos] = order;
                slots[pos] = i;
            }
        }
        std::vector<bool> keep(end);
        for (size_t i = slots.empty() ? end : slots.back(); i != end; i = previous[i]) keep[i] = true;
        Patch out;
        for (size_t i = 0; i < end; ++i)
            if (!keep[i]) out.push_back({i, tiles[i].folder ? tiles[i] : Tile{tiles[i].id}});
        return out;
    }

    std::optional<Tiles> expand(std::span<const Placement> patch) const
    {
        if (patch.size() > defaults.size()) return {};
        Sources placed;
        size_t count = defaults.size();
        for (const auto& [position, tile] : patch) {
            if (!validId(tile.id)) return {};
            if (tile.folder) {
                if (tile.appIds.size() < 2 || tile.appIds.size() > count) return {};
                count -= tile.appIds.size() - 1;
                for (const auto& id : tile.appIds)
                    if (!validId(id) || !placed.insert(id).second) return {};
            } else if (!tile.appIds.empty() || !lookup(tile.id) || !placed.insert(tile.id).second) return {};
        }
        Tiles next;
        auto rest = defaults.begin();
        for (size_t i = 0; i < count; ++i) {
            if (!patch.empty() && patch.front().position == i) {
                const auto& tile = patch.front().tile;
                next.push_back(tile.folder ? tile : *lookup(tile.id));
                patch = patch.subspan(1);
            } else {
                while (rest != defaults.end() && placed.contains(rest->id)) ++rest;
                if (rest == defaults.end()) return {};
                next.push_back(*rest++);
            }
        }
        if (!patch.empty() || !valid(next)) return {};
        return next;
    }

    bool commit(Tiles next)
    {
        if (!write || !valid(current) || !valid(next)) return false;
        const auto patch = diff(next);
        undoStack.push_back(diff(current));
        if (!write(patch)) {
            undoStack.pop_back();
            return false;
        }
        if (undoStack.size() > 16) undoStack.pop_front();
        current.swap(next);
        return true;
    }
};
} // namespace vitra::dock::launcher
