// Adapted 2026-12-31 for Vitra from two MIT implementations:
// MacDock e625164, src/dock/{motion,frame}.rs and src/rendering/gfx.rs
// Copyright (c) 2026 Jayson Christopher Lim
// Atrium Desktop 8fda9ca, native/core/render/hover_wave_hot.cpp
// Copyright (c) 2026 wynter-yaxley and Atrium Desktop contributors
// C++20 port for equal-width app slots. No item IDs, windows, clocks or renderer.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <optional>
#include <span>

namespace vitra::motion {

// All positions and lengths use one coordinate system. A missing pointer means
// leave. The caller excludes separators and menu buttons from the application row.
enum class Curve { MacDock, Atrium };

struct Grid {
    double firstCenter, bottom, size, pitch, magnification;
    Curve curve{Curve::MacDock};
    // A fixed glass plate spends the gap inside each button first. Free rows
    // (e.g. a launcher without a trailing menu) may grow in both directions.
    bool fixedSlots{};

    bool operator==(const Grid&) const = default;
};

struct Tile {
    double left, top, size;

    bool contains(double x, double y) const
    {
        return left <= x && x < left + size && top <= y && y < top + size;
    }
};

namespace detail {

// Atrium WaveArea. The difference of two mapped edges is the average
// magnification over the whole icon, even when it straddles the cutoff.
inline double waveArea(double x)
{
    if (x >= 1) return .5;
    if (x <= -1) return -.5;
    constexpr double pi = std::numbers::pi;
    return x / 2 + std::sin(pi * x) / (2 * pi);
}

inline double wave(const Grid& grid, double distance)
{
    const double radius = 3 * grid.pitch;
    const double q = distance / radius;
    if (grid.curve == Curve::Atrium) {
        const double half = grid.size / (2 * radius);
        return std::clamp((waveArea(q + half) - waveArea(q - half)) / (2 * half), 0., 1.);
    }
    if (std::abs(q) >= 1) return 0;
    const double c = std::cos(q * std::numbers::pi / 2);
    return c * c * c * c;
}

// MacDock swept_wave. Slow motion samples the segment midpoint, faster
// passes integrate its path with more weight at the newest end.
inline double swept(const Grid& grid, double d, double segment)
{
    const double radius = 3 * grid.pitch;
    if (std::abs(segment) <= .14 * radius) return wave(grid, d + .5 * segment);
    const double tip = wave(grid, d);
    const double path = (5 * tip + 3 * wave(grid, d + .25 * segment) + 5 * wave(grid, d + .5 * segment) +
                         2 * wave(grid, d + .75 * segment) + wave(grid, d + segment)) / 16;
    const double mix = std::min(1., std::abs(segment) / (.16 * radius));
    return tip + (path - tip) * mix * mix * (3 - 2 * mix);
}

struct Scale {
    double value{1}, velocity{};

    // MacDock glide. Reuse one exponential per row rather than per tile.
    void glide(double goal, double dt, double omega, double decay)
    {
        const double joint = velocity + omega * (value - goal);
        value = goal + (value - goal + joint * dt) * decay;
        velocity = (velocity - omega * joint * dt) * decay;
        if (std::abs(value - goal) < .001 && std::abs(velocity) < .06) {
            value = goal;
            velocity = 0;
        }
    }
};
} // namespace detail

class HoverRow {
public:
    static constexpr std::size_t capacity = 40;
    // Only true while another animation frame is required. Each layout change
    // invalidates the previous pointer segment (DPI change, pagination, resize).
    // Reset the row on a page change if its geometry and count stay identical.
    bool advance(Grid grid, std::size_t count, std::optional<double> pointerX,
                 double seconds, bool reduced, bool dragging = false)
    {
        if (count == 0 || count > tiles_.size() || !std::isfinite(grid.firstCenter) ||
            !std::isfinite(grid.bottom) || !std::isfinite(grid.size) || !std::isfinite(grid.pitch) ||
            !std::isfinite(grid.magnification) || grid.size < 1 || grid.pitch < grid.size ||
            grid.magnification < 1 || grid.magnification > 4 ||
            (grid.fixedSlots && grid.size * grid.magnification > grid.pitch)) {
            reset();
            return false;
        }
        if (count_ != count || grid_ != grid) {
            reset();
            count_ = count;
            grid_ = grid;
        }

        const bool active = pointerX && std::isfinite(*pointerX) && !dragging;
        if (active) focus_ = *pointerX;
        const double delta = last_ ? *last_ - focus_ : 0;
        const bool sweep = active && !reduced && delta != 0 && std::abs(delta) < 3 * grid.pitch;
        if (active) last_ = focus_;
        else last_.reset();

        // MacDock follow_wave. Bound the number of substeps after a stalled
        // frame. Reduced motion and reordering never replay a pointer path.
        const double elapsed = std::isfinite(seconds) ? std::clamp(seconds, 0., .1) : 0;
        const int steps = sweep ? std::clamp(int(std::ceil(elapsed * 240)), 1, 12) : 1;
        const double dt = elapsed / steps;
        const double omega = active ? 58 : 34;
        const double decay = std::exp(-omega * dt);
        const double zoom = grid.magnification - 1;
        const double segment = delta / steps;

        bool moving = false;
        double shift = 0;
        for (std::size_t i = 0; i < count; ++i) {
            // Never feed expanded coordinates back into the next sample.
            const double d = focus_ - (grid.firstCenter + double(i) * grid.pitch);
            const double target = active ? 1 + zoom * detail::wave(grid, d) : 1;
            auto& scale = scales_[i];
            if (reduced || dragging) {
                scale = {target, 0};
            } else if (sweep) {
                for (int j = steps - 1; j >= 0; --j)
                    scale.glide(1 + zoom * detail::swept(grid, d + j * segment, segment), dt, omega, decay);
            } else {
                scale.glide(target, dt, omega, decay);
            }
            scale.value = std::clamp(scale.value, 1., grid.magnification);
            moving |= scale.value != target || scale.velocity != 0;
            // MacDock focus_offset. Split the actual expansion around the
            // pointer so the first and last icons keep their resting centres.
            const double t = std::clamp(-d / grid.pitch, -.5, .5);
            const double balance = t * (1 - .096 * (1 - 4 * t * t));
            shift += grid.size * (scale.value - 1) * (balance - .5);
        }

        double left = grid.firstCenter - grid.size / 2 + shift;
        for (std::size_t i = 0; i < count; ++i) {
            const double width = grid.size * scales_[i].value;
            double x = left;
            if (grid.fixedSlots) {
                // Preserve the wave's offset near the pointer without moving
                // distant icons or shifting a neighbour across a hit boundary.
                const double rest = grid.firstCenter + i * grid.pitch - width / 2;
                const double room = std::max(0., (grid.pitch - width) * .5 - 1);
                const double limit = std::min(room, width - grid.size);
                x = rest + std::clamp(left - rest, -limit, limit);
            }
            tiles_[i] = {x, grid.bottom - width, width};
            left += width + (grid.pitch - grid.size);
        }
        return moving;
    }

    std::span<const Tile> tiles() const { return {tiles_.data(), count_}; }

    int hit(double x, double y) const
    {
        for (std::size_t i = 0; i < count_; ++i)
            if (tiles_[i].contains(x, y)) return int(i);
        return -1;
    }

    void reset()
    {
        count_ = 0;
        scales_.fill({});
        last_.reset();
        focus_ = 0;
    }

private:
    Grid grid_{};
    std::size_t count_{};
    std::array<Tile, capacity> tiles_{};
    std::array<detail::Scale, capacity> scales_{};
    std::optional<double> last_;
    double focus_{};
};

} // namespace vitra::motion
