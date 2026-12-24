#include "agent/mcp/platform/endpoint.h"
#include "protocol/platform/paths.h"

#include <cstdlib>

namespace caliper_builder::mcp {
std::filesystem::path api_profile_dir() {
    const auto* home = std::getenv("HOME");
    if (!home || !*home) return {};
    return caliper::platform::app_data_dir();
}
}
