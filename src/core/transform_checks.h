// Blueprint validation and tensor execution share these slice and axis rules.
// Each caller owns the result and supplies its error code and field path.
// The functions keep no state and run on the caller's thread.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace caliper_builder::transform_checks {

template<class Transform>
bool mixed_slice(const Transform& t) {
    return t.index && (t.start || t.stop || t.step);
}

inline constexpr char kMixedSlice[] =
    "A slice takes either `index` or `start`, `stop` and `step`, not both.";

inline std::string axis_limit(const std::string& field, std::size_t rank) {
    return field + " lists at most " + std::to_string(rank) + " axes.";
}

inline std::string duplicate_axis(std::int64_t axis) {
    return "Axis " + std::to_string(axis) + " is listed twice.";
}

inline std::string index_out_of_range(std::int64_t index, std::int64_t size) {
    return "Index " + std::to_string(index) + " is outside an axis of size " + std::to_string(size) + ".";
}

}  // namespace caliper_builder::transform_checks
