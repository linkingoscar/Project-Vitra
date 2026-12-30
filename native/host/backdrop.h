#pragma once

#include <cstdint>
#include <vector>

namespace vitra {

// Opaque, top-down BGRA8. The stage owns this image, independent of the lens.
std::vector<std::uint32_t> makeBackdrop(int width, int height, float scale);

} // namespace vitra
