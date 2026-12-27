// The demo report formats catalog status as a table or JSON.
#pragma once

#include "cli/demo_status.h"

#include <iosfwd>

namespace caliper_host {

// Formats a download size for display (for example: "0 B", "67 MB", "~14.5 GB").
std::string format_demo_size(std::uint64_t bytes, bool estimate);

int write_demo_report(const DemoCatalogState& state, bool json, std::ostream& out);

}  // namespace caliper_host
