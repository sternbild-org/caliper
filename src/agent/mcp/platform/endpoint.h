#pragma once

#include <filesystem>

namespace caliper_builder::mcp {
// The client must find an existing profile. Never create one or fall back to a temporary folder.
std::filesystem::path api_profile_dir();
}
