// The interpreter search uses the directory separators of the operating system.
// Read-only queries accept arbitrary command names and retain no state.
#pragma once

#include <string_view>

namespace caliper_builder {
bool has_directory_separator(std::string_view name);
}
