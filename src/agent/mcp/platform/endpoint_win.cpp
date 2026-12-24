#include "agent/mcp/platform/endpoint.h"

#include <cstdlib>

namespace caliper_builder::mcp {
std::filesystem::path api_profile_dir() {
    const auto* profile = std::getenv("APPDATA");
    if (!profile || !*profile) return {};
    return std::filesystem::path(profile) / "Caliper";
}
}
