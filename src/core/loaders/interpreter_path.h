// The host shell defines how a search path separates directories.
// Read-only queries accept arbitrary command names and retain no state.
#pragma once

#include <string_view>

namespace caliper_builder {
bool has_directory_separator(std::string_view name);
}
