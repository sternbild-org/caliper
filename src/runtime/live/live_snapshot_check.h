// Check a live snapshot before the frame thread updates a panel.
// The caller supplies a core with a renderer and keeps the tensors.
// A refusal writes the reason to why and leaves the panel unchanged.
#pragma once

#include <caliper/live_views.h>

#include <cstdint>
#include <string>

namespace caliper_live_views {

const char* kind_name(int32_t kind);
bool validate(CaliperCore* core, const CaliperLiveSnapshot& snapshot, std::string* why);

}  // namespace caliper_live_views
