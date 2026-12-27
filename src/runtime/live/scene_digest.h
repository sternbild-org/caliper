// Scene digests identify mark and texture data by their bytes.
// Any thread can mix bytes into its own digest. The host owns the caches.
// A part name outside the scene path grammar gets a path from its digest.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace caliper_live_views {

std::uint32_t float_bits(float v);
std::uint64_t fnv1a_init();
void fnv1a_mix_bytes(std::uint64_t& h, const void* data, std::size_t n);

template <class T>
void fnv1a_mix(std::uint64_t& h, const T& v) {
    fnv1a_mix_bytes(h, &v, sizeof(T));
}

std::string luau_part_entity_path(std::string_view part_id);

}  // namespace caliper_live_views
