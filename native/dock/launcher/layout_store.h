#pragma once
#include "layout.h"
#include "secure_profile.h"

namespace vitra::dock::launcher {
namespace layout_store {

// A sparse patch stores only displaced source IDs and explicit groups.
// Lengths, positions and member counts are single UTF-16 units, bounded by
// Layout's 4,096-source catalog. No display titles, commands or history.
inline constexpr std::wstring_view magic = L"VitraLayout1";

inline bool save(std::span<const Placement> patch, std::vector<uint8_t>& revision)
{
    if (patch.size() > 4096) return false;
    std::wstring plain(magic);
    const auto field = [&](const std::wstring& value) {
        if (value.empty() || value.size() > 1023 ||
            plain.size() + 1 + value.size() > preferences::maxBytes / sizeof(wchar_t)) return false;
        plain.push_back(wchar_t(value.size()));
        plain += value;
        return true;
    };
    plain.push_back(wchar_t(patch.size()));
    for (const auto& [position, tile] : patch) {
        if (position >= 4096 || tile.appIds.size() > 4096) return false;
        plain.push_back(wchar_t(position));
        plain.push_back(wchar_t(tile.appIds.size()));
        if (!field(tile.id)) return false;
        if (tile.folder && !field(tile.name)) return false;
        for (const auto& id : tile.appIds)
            if (!field(id)) return false;
    }
    return preferences::sealAndReplace(VG_LAYOUT, plain, revision);
}

inline bool restore(Layout& model, std::wstring_view text, bool completeCatalog)
{
    if (!text.starts_with(magic) || text.size() == magic.size()) return false;
    text.remove_prefix(magic.size());
    const size_t count = text.front();
    if (count > 4096) return false;
    text.remove_prefix(1);
    const auto field = [&](std::wstring& out, size_t limit) {
        if (text.empty()) return false;
        const size_t length = text.front();
        if (!length || length > limit || length >= text.size()) return false;
        out.assign(text.substr(1, length));
        text.remove_prefix(1 + length);
        return true;
    };
    std::vector<Placement> patch;
    for (size_t n = 0; n < count; ++n) {
        if (text.size() < 2) return false;
        Placement entry{text[0], {}};
        auto& tile = entry.tile;
        const size_t members = text[1];
        text.remove_prefix(2);
        if (members == 1 || members > 4096 || !field(tile.id, 1023)) return false;
        tile.folder = members != 0;
        if (tile.folder && !field(tile.name, 64)) return false;
        for (size_t i = 0; i < members; ++i)
            if (!field(tile.appIds.emplace_back(), 1023)) return false;
        patch.push_back(std::move(entry));
    }
    // Layout validates ownership, group IDs, uniqueness, and catalog order.
    return text.empty() && model.restore(patch, completeCatalog);
}
} // namespace layout_store

// Only a completed scan can distinguish absent apps from a partial index.
// Strict callers still reject unresolved IDs. Neither path rewrites on load.
inline std::optional<Layout> loadLayout(const std::filesystem::path& directory,
                                        std::span<const AppEntry> apps, bool completeCatalog = false)
{
    if (directory.empty()) return {};
    preferences::Buffer clear;
    std::vector<uint8_t> bytes;
    if (!preferences::openSealed(directory / L"layout.v1", clear, bytes)) return {};
    Layout model([revision = std::move(bytes)](std::span<const Placement> patch) mutable {
        return layout_store::save(patch, revision);
    });
    if (!model.refresh(apps)) return {};
    if (clear.data.cbData && !layout_store::restore(model, {
            reinterpret_cast<const wchar_t*>(clear.data.pbData), clear.data.cbData / sizeof(wchar_t)},
            completeCatalog)) return {};
    return model;
}
} // namespace vitra::dock::launcher
