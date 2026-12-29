#pragma once

#include "compute/live/live_shm.h"

#include <string>

namespace caliper_live {

// True while the producer of a version 2 record runs. That version has no token file, and
// its record names the segments that its own viewer removes. This version thus never
// changes such a record.
bool version_2_runs(const std::string& path, const SessionFile& record);

}  // namespace caliper_live
