// One vertex per sprite. Each float4 holds clip x, clip y, the point size in pixels and padding.
#pragma once

#include <cstdint>
#include <functional>
#include <vector>

namespace picture_test {

using DrawSprites = std::function<void(const std::vector<float>& vertices, std::vector<uint8_t>& rgba)>;
DrawSprites point_sprites(uint32_t side);

}  // namespace picture_test
