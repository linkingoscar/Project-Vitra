#pragma once
#include "displays.h"

namespace vitra::dock::profiles {
struct Link {
    uint64_t key{}, model{}, profile{};
    bool operator==(const Link&) const = default;
};

// Only route evidence, never titles, paths, DWM handles or capture state.
// The old 8-byte displays.v1 is read if no v1 link map has been committed.
struct Map {
    uint64_t version{}, home{};
    std::vector<Link> links;
    bool operator==(const Map&) const = default;
    std::vector<uint8_t> encode() const;
    static std::optional<Map> decode(std::span<const uint8_t> bytes);
    DisplayTopology classify(uint64_t revision, std::vector<Screen> screens) const;
    std::optional<uint64_t> select(const DisplayTopology& scan, uint64_t satellite) const;
    bool save(Map next);
};

// Tests supply the same value-only snapshots as Displays::refresh.
int prepare(std::vector<Screen> screens);
} // namespace vitra::dock::profiles

namespace vitra::dock {
struct Displays::Profile {
    profiles::Map links;
    std::optional<Screen> previous;
    bool managed{}, attached{}, valid{};
    static std::unique_ptr<Profile> startup();
};
} // namespace vitra::dock
