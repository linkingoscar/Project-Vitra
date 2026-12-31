#pragma once

// I0 supplies the unmodified Atrium Desktop launchpad model (8fda9ca,
// native/core/ui/launchpad_model.h, MIT, third-party/atrium-dock/LICENSE).
#include "app_index.h"
#include "atrium/launchpad_model.h"
#include "categories.h"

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

    const Tiles& tiles() const { return previewing() ? proposal : current; }
    bool canUndo() const { return !undoStack.empty(); }

    std::vector<AppEntry> entries(std::optional<size_t> group) const
    {
        std::vector<AppEntry> result;
        if (!group) {
            for (const auto& tile : tiles()) result.push_back({tile.name, tile.id});
        } else if (*group < tiles().size()) {
            for (const auto& id : tiles()[*group].appIds) {
                const auto app = lookup(id);
                result.push_back({app->name, app->id});
            }
        }
        return result;
    }

    std::wstring newGroupId() const
    {
        Sources used;
        for (const auto& row : saved) used.insert(row.tile.id);
        for (unsigned i = 1; ; ++i) {
            auto id = L"group:" + std::to_wstring(i);
            if (!used.contains(id) && !index.contains(id)) return id;
        }
    }

    // Only a complete snapshot may change membership. An interrupted scan
    // invalidates pending edits without interpreting absent IDs as uninstalls.
    bool refresh(std::span<const AppEntry> apps, bool complete = true)
    {
        cancelPreview();
        writable = false;
        undoStack.clear();
        if (!complete || apps.size() > 4096) return false;
        Layout next({});
        for (const auto& app : apps) {
            if (!validId(app.source)) return false;
            if (next.index.emplace(app.source, next.defaults.size()).second)
                next.defaults.push_back({app.source, app.label});
        }
        if (!next.project(saved, true)) return false;
        index.swap(next.index);
        defaults.swap(next.defaults);
        publish(next);
        writable = true;
        return true;
    }

    // Legacy loaders are strict. I may opt in only after S4 attests that
    // the catalog is complete. Recovery never rewrites the loaded patch.
    bool restore(std::span<const Placement> patch, bool allowMissing = false)
    {
        cancelPreview();
        if (!writable || !replace(patch, allowMissing, false)) return false;
        undoStack.clear();
        return true;
    }

    bool previewing() const { return !proposal.empty(); }
    void cancelPreview() { proposal.clear(); previewCatalog = 0; }

    bool preview(uint64_t completeCatalog, Classifier classifier = classify)
    {
        cancelPreview();
        if (!writable || !completeCatalog || !classifier) return false;
        std::map<std::wstring, size_t> groups;
        Tiles draft;
        Sources used;
        for (const auto& row : saved) used.insert(row.tile.id);
        size_t number = 0;
        for (const auto& tile : current) {
            std::wstring title;
            if (!tile.folder && !pinned.contains(tile.id))
                title = classifier({tile.name, tile.id});
            if (title.empty()) {
                draft.push_back(tile);
                continue;
            }
            auto [where, first] = groups.emplace(title, draft.size());
            if (first) {
                std::wstring id;
                do { id = L"group:" + std::to_wstring(++number); }
                while (index.contains(id) || used.contains(id));
                draft.push_back({id, title, true});
            }
            draft[where->second].appIds.push_back(tile.id);
        }
        for (const auto& [title, i] : groups)
            if (draft[i].appIds.size() == 1) draft[i] = *lookup(draft[i].appIds.front());
        if (draft.size() == current.size() || !valid(draft)) return false;
        proposal.swap(draft);
        previewCatalog = completeCatalog;
        return true;
    }

    bool applyPreview(uint64_t completeCatalog)
    {
        Tiles draft;
        draft.swap(proposal);
        return std::exchange(previewCatalog, 0) == completeCatalog && !draft.empty() && commit(std::move(draft));
    }

    bool move(size_t from, size_t to)
    {
        auto next = current;
        return atrium::ReorderTiles(next, from, to) && commit(std::move(next), {current[from].id});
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
        Sources changed{app->id, next[group].id};
        next.insert(next.begin() + std::ptrdiff_t(to), *app);
        return commit(std::move(next), std::move(changed));
    }

    bool dissolve(size_t group)
    {
        if (group >= current.size() || !current[group].folder) return false;
        auto next = current;
        auto at = next.erase(next.begin() + std::ptrdiff_t(group));
        for (const auto& id : current[group].appIds) at = next.insert(at, *lookup(id)) + 1;
        const auto& ids = current[group].appIds;
        return commit(std::move(next), Sources(ids.begin(), ids.end()));
    }

    bool undo()
    {
        if (previewing() || !canUndo() || !replace(undoStack.back(), true, true)) return false;
        undoStack.pop_back();
        return true;
    }

private:
    Writer write;
    std::map<std::wstring, size_t, SourceOrder> index;
    Tiles defaults, current;
    std::deque<Patch> undoStack;
    bool writable{};
    Patch saved, absent;
    Sources pinned;
    std::map<std::wstring, Tile, SourceOrder> partial;
    Tiles proposal;
    uint64_t previewCatalog{};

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
    Patch diff(const Tiles& tiles, const Sources& changed) const
    {
        const auto end = tiles.size();
        std::vector<size_t> tails, slots, previous(end, end);
        for (size_t i = 0; i < end; ++i) {
            if (tiles[i].folder || pinned.contains(tiles[i].id) || changed.contains(tiles[i].id)) continue;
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

    // Keep the complete persisted records separate from clickable tiles. A
    // missing group can have zero, one or several visible members. Validate
    // ownership even for IDs not currently in the index.
    bool project(std::span<const Placement> patch, bool allowMissing)
    {
        if (patch.size() > 4096) return false;
        Sources claimed, groups;
        Patch visible;
        size_t count = defaults.size(), nextSlot = 0;
        const auto claim = [&](const std::wstring& id) {
            return validId(id) && !groups.contains(id) && claimed.insert(id).second;
        };
        for (const auto& [slot, tile] : patch) {
            if (slot < nextSlot || slot >= 4096 || !validId(tile.id)) return false;
            nextSlot = slot + 1;
            Tile shown{tile.id, tile.name, tile.folder};
            if (tile.folder) {
                if (index.contains(tile.id) || claimed.contains(tile.id) || !groups.insert(tile.id).second ||
                    tile.appIds.size() < 2 || tile.appIds.size() > 4096 || tile.name.size() > 64 ||
                    tile.name.find_first_not_of(L" \t") == std::wstring::npos ||
                    tile.name.find_first_of(L"\r\n\0", 0, 3) != std::wstring::npos) return false;
                for (const auto& id : tile.appIds) {
                    if (!claim(id)) return false;
                    if (auto app = lookup(id)) shown.appIds.push_back(app->id);
                }
                if (shown.appIds.size() < tile.appIds.size()) {
                    if (!allowMissing) return false;
                    if (shown.appIds.empty()) {
                        absent.push_back({slot, tile});
                        continue;
                    }
                    if (shown.appIds.size() == 1) shown = *lookup(shown.appIds.front());
                    partial.emplace(shown.id, tile);
                }
                if (shown.folder) count -= shown.appIds.size() - 1;
            } else {
                if (!tile.appIds.empty() || !claim(tile.id)) return false;
                if (!lookup(tile.id)) {
                    if (!allowMissing) return false;
                    absent.push_back({slot, tile});
                    continue;
                }
            }
            if (!shown.folder) pinned.insert(shown.id);
            visible.push_back({slot - absent.size(), std::move(shown)});
        }
        if (claimed.size() > 4096 || visible.size() > count) return false;
        // Unrecorded defaults can also have disappeared ahead of a saved slot.
        if (allowMissing)
            for (size_t i = visible.size(); i > 0; --i)
                visible[i-1].position = std::min(visible[i-1].position, --count);
        auto rebuilt = expand(visible);
        if (!rebuilt) return false;
        current.swap(*rebuilt);
        saved.assign(patch.begin(), patch.end());
        return true;
    }

    void publish(Layout& draft)
    {
        current.swap(draft.current);
        saved.swap(draft.saved);
        pinned.swap(draft.pinned);
        partial.swap(draft.partial);
        absent.swap(draft.absent);
    }

    bool replace(std::span<const Placement> patch, bool allowMissing, bool persist)
    {
        Layout draft({});
        draft.index = index;
        draft.defaults = defaults;
        if (!draft.project(patch, allowMissing)) return false;
        if (persist && (!writable || !write || !write(patch))) return false;
        publish(draft);
        return true;
    }

    bool commit(Tiles next, Sources changed = {})
    {
        if (!writable || previewing() || !write || !valid(next)) return false;
        auto patch = diff(next, changed);
        // Carry hidden members through unrelated edits, even if the user
        // reorders their visible group. Never silently split a partial group.
        size_t retained = 0;
        for (auto& row : patch) {
            const auto it = partial.find(row.tile.id);
            if (it == partial.end()) continue;
            auto original = it->second;
            if (row.tile.folder) {
                auto members = original.appIds;
                std::erase_if(members, [&](auto& id) { return !lookup(id); });
                if (members.size() != row.tile.appIds.size()) return false;
                for (size_t i = 0; i < members.size(); ++i)
                    if (lookup(members[i])->id != row.tile.appIds[i]) return false;
                original.name = row.tile.name;
            }
            row.tile = std::move(original);
            ++retained;
        }
        if (retained != partial.size()) return false;
        size_t slots = next.size();
        for (auto row : absent) {
            row.position = std::min(row.position, slots++);
            auto at = std::lower_bound(patch.begin(), patch.end(), row.position,
                [](const Placement& p, size_t pos) { return p.position < pos; });
            for (auto i = at; i != patch.end(); ++i) ++i->position;
            patch.insert(at, std::move(row));
        }
        undoStack.push_back(saved);
        if (!replace(patch, true, true)) {
            undoStack.pop_back();
            return false;
        }
        if (undoStack.size() > 16) undoStack.pop_front();
        return true;
    }
};
} // namespace vitra::dock::launcher
