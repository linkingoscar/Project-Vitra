#include "backdrop.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace vitra {
namespace {

float bell(float x)
{
    const float t = 1.0f / (1.0f + x * x);
    return t * t;
}

// Antialias strokes in physical pixels, including fractional DPI scales.
float stroke(float offset, float radius)
{
    return std::clamp(radius + 0.5f - std::abs(offset), 0.0f, 1.0f);
}

float repeat(float x, float period)
{
    return x - std::round(x / period) * period;
}

struct Axis {
    float fine, cross, arm;
};

Axis grid(float distance, float scale)
{
    const float pitch = 40.0f * scale;
    const float major = repeat(distance, 4.0f * pitch);
    return {stroke(repeat(distance, pitch), 0.48f * scale),
            stroke(major, 0.65f * scale), stroke(major, 4.0f * scale)};
}

struct Column {
    Axis grid;
    float blue, violet, blend;
    float crest, fold, spacing;
};

std::uint32_t channel(float value)
{
    return static_cast<std::uint32_t>(std::min(value + 0.5f, 255.0f));
}

} // namespace

std::vector<std::uint32_t> makeBackdrop(int width, int height, float scale)
{
    if (width <= 0 || height <= 0 || !std::isfinite(scale) || scale <= 0)
        return {};

    // Curves are anchored to the canvas. Only the grid and fine details use DIP.
    constexpr float tau = 2.0f * std::numbers::pi_v<float>;
    const float w = static_cast<float>(width), h = static_cast<float>(height);
    std::vector<Column> columns(width);
    for (int x = 0; x < width; ++x) {
        const float u = (x + 0.5f) / w;
        const float crest = 0.50f - 0.16f * (u - 0.5f) + 0.09f * std::sin(tau * (1.22f * u - 0.294f));
        const float fold = 0.59f - 0.18f * (u - 0.42f) + 0.081f * std::cos(tau * (1.42f * u - 0.09f));
        columns[x] = {
            grid(x + 0.5f - w * 0.5f, scale),
            bell((u - 0.24f) * 2.3f), bell((u - 0.81f) * 2.5f),
            u * u * (3.0f - 2.0f * u),
            crest * h, fold * h,
            std::max(4.0f * scale, h * (0.009f + 0.041f * std::abs(crest - fold)))
        };
    }

    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(width) * height);
    auto output = pixels.begin();
    for (int y = 0; y < height; ++y) {
        const float py = y + 0.5f, v = py / h;
        const auto row = grid(py - h * 0.5f, scale);
        const float sky = bell((v - 0.47f) * 2.3f);
        const float haze = bell((v - 0.31f) * 2.1f);
        for (const auto& c : columns) {
            const float cyan = c.blue * sky;
            const float violet = c.violet * haze;
            const float d = py - c.crest, f = py - c.fold;

            // Each fold has a sharp lip and a softer, asymmetric falloff.
            // The varying line pitch gives the lens fine contours to refract.
            const float band = bell(d / (d < 0 ? h * 0.041f : h * 0.135f));
            const float threads = stroke(repeat(d, c.spacing), 0.56f * scale)
                                * bell(d / (c.spacing * 12.0f));
            const float silk = 0.42f * band + 0.23f * threads + 0.20f * bell(d / (h * 0.21f));
            const float ribbon = 0.32f * bell(f / (f < 0 ? h * 0.08f : h * 0.026f))
                               + 0.14f * stroke(repeat(f, c.spacing * 1.6f), 0.48f * scale)
                                       * bell(f / (h * 0.105f));
            const float shine = 81.0f * bell(d / (1.5f * scale)) + 47.0f * bell(f / (1.1f * scale));
            const float cross = std::max(c.grid.cross * row.arm, c.grid.arm * row.cross);
            const float lines = (0.52f + 0.48f * sky)
                              * (19.0f * std::max(c.grid.fine, row.fine) + 68.0f * cross);
            const float r = 9 + 13 * cyan + 33 * violet + silk * (24 + 125 * c.blend) + 102 * ribbon + shine + 0.77f * lines;
            const float g = 15 + 39 * cyan + 12 * violet + silk * (178 - 98 * c.blend) + 67 * ribbon + shine + 0.91f * lines;
            const float b = 38 + 51 * cyan + 58 * violet + silk * 151 + 150 * ribbon + shine + lines;
            *output++ = 0xff000000u | (channel(r) << 16) | (channel(g) << 8) | channel(b);
        }
    }
    return pixels;
}

} // namespace vitra
