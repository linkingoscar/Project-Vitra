#pragma once
#include <windows.h>
#include <span>

namespace vitra::dock {
// Behavior reference: Seelen UI 63c14f8, display_config.rs (matching_paths).
// A stale source index must not silently turn a clone into a single path.
inline const POINTL* sourcePosition(const DISPLAYCONFIG_PATH_INFO& path,
                                    std::span<const DISPLAYCONFIG_MODE_INFO> modes)
{
    const auto& source = path.sourceInfo;
    if (source.modeInfoIdx >= modes.size()) return nullptr;
    const auto& mode = modes[source.modeInfoIdx];
    if (mode.infoType != DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE || mode.id != source.id ||
        mode.adapterId.HighPart != source.adapterId.HighPart ||
        mode.adapterId.LowPart != source.adapterId.LowPart) return nullptr;
    return &mode.sourceMode.position;
}
} // namespace vitra::dock
