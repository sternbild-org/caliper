// Use the 64-bit FNV-1a offset basis and prime for scene data and part names.
#include "runtime/live/scene_digest.h"

#include "runtime/scene/path.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>

namespace caliper_live_views {
namespace {

std::string hex_u64(std::uint64_t v) {
    char buf[17];
    std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(v));
    return std::string(buf);
}

}  // namespace

std::uint32_t float_bits(float v) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    return bits;
}

std::uint64_t fnv1a_init() {
    return 14695981039346656037ull;
}

void fnv1a_mix_bytes(std::uint64_t& h, const void* data, std::size_t n) {
    const auto* p = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0; i < n; ++i) {
        h ^= static_cast<std::uint64_t>(p[i]);
        h *= 1099511628211ull;
    }
}

// SceneTree entity paths forbid leading '/' and restrict segments to [A-Za-z0-9_.-]{1,63}.
std::string luau_part_entity_path(std::string_view part_id) {
    std::string candidate = "luau/";
    candidate.append(part_id.data(), part_id.size());
    if (part_id.find('/') == std::string_view::npos && caliper_scene::valid_path(candidate))
        return candidate;
    std::uint64_t h = fnv1a_init();
    fnv1a_mix_bytes(h, part_id.data(), part_id.size());
    return "luau/id_" + hex_u64(h);
}

}  // namespace caliper_live_views
