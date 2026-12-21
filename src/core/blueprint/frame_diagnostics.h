// Blueprint checks and offscreen draws share the same warning text.
// Each call returns its own string and reads no shared mutable state.
#pragma once

#include <nlohmann/json.hpp>

#include <string>

namespace caliper_builder::blueprint {

inline std::string format_frame_ms(double ms) {
    // Use the same round-trip decimal text as the numeric check result.
    return nlohmann::json(ms).dump();
}

inline std::string slow_frame_warning(const char* kind, const std::string& id, const char* phase,
                                      double frame_ms, double cap_ms) {
    return std::string(kind) + " '" + id + "' " + phase + " frame time was " + format_frame_ms(frame_ms) +
           " ms, exceeding its " + format_frame_ms(cap_ms) +
           " ms quality frame budget. To reduce frame time, draw less in a frame or move the work into a program.";
}

}  // namespace caliper_builder::blueprint
