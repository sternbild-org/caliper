#pragma once
#include <caliper/caliper.hpp>

namespace caliper::detail {
// A trainer can name a link file explicitly or inherit one from the launcher.
// Both paths publish a complete URL before the viewer can open the file.
CALIPER_CPP_API bool write_run_link(const std::string& path, const std::string& line, std::string* error);
CALIPER_CPP_API int sender_pid();
}
