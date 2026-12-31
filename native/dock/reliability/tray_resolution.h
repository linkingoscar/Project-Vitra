#pragma once

#include "../tray_organizer.h"
#include "atrium/tray_target.h"

namespace vitra::dock::tray_resolution {

inline atrium::tray::ShellSession session(const TrayIdentity& key)
{
    return {key.pid, key.started, reinterpret_cast<UINT_PTR>(key.area)};
}

// The preference fingerprint can be derived from the caption. It cannot
// supply Atrium's record identity, nor can an executable identify a button.
inline atrium::tray::TargetKey target(const TrayButton& item)
{
    return {session(item.key), item.key.runtime, {}, {}, item.label};
}

struct Match {
    TrayStatus status;
    size_t index{SIZE_MAX};
};

// Borrow one complete scan. Resolve before discarding any duplicates, even
// if one member of a duplicate group has a bad or changed caption.
class Scan {
public:
    explicit Scan(std::span<const TrayButton> items) : buttons(items)
    {
        for (const auto& item : buttons) keys.push_back(target(item));
    }

    Match resolve(const TrayButton& request, const TrayIdentity& area) const
    {
        if (!request.matchesInvocation(request)) return {TrayStatus::Stale};
        const auto result = atrium::tray::ResolveTarget(target(request), session(area), keys);
        if (result.reason == atrium::tray::Resolution::Ambiguous) return {TrayStatus::Ambiguous};
        if (result.reason != atrium::tray::Resolution::Runtime ||
            !buttons[result.index].matchesInvocation(request)) return {TrayStatus::Stale};
        return {TrayStatus::Ready, result.index};
    }

private:
    std::span<const TrayButton> buttons;
    std::vector<atrium::tray::TargetKey> keys;
};

// Only the survivors receive session IDs, ordering and preference edits.
inline TrayResult usable(TrayResult read, unsigned& ambiguous, unsigned& stale)
{
    ambiguous = stale = 0;
    if (read.status != TrayStatus::Ready) return {read.status};
    if (read.items.size() > VG_TRAY_LIMIT) return {};
    if (read.items.empty()) return {TrayStatus::Empty};
    const auto area = std::find_if(read.items.begin(), read.items.end(), [](const auto& item) {
        return session(item.key).Valid();
    });
    if (area == read.items.end()) return {TrayStatus::Stale};
    for (const auto& item : read.items) {
        const auto shell = session(item.key);
        if (shell.Valid() && shell != session(area->key)) return {TrayStatus::Stale};
    }
    const Scan scan(read.items);
    TrayResult result{TrayStatus::Ready};
    for (const auto& item : read.items) {
        const auto match = scan.resolve(item, area->key);
        if (match.status == TrayStatus::Ready) result.items.push_back(item);
        else if (match.status == TrayStatus::Ambiguous) ++ambiguous;
        else ++stale;
    }
    if (result.items.empty()) result.status = ambiguous ? TrayStatus::Ambiguous : TrayStatus::Stale;
    return result;
}

} // namespace vitra::dock::tray_resolution
