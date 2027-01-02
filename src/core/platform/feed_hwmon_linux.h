#pragma once
// One hwmon input supplies the fan channel until the next provider start.
#include <filesystem>
#include <optional>

namespace caliper_host::hwmon {

std::filesystem::path find_fan(const std::filesystem::path& root);
std::optional<float> fan_speed(const std::filesystem::path& input);

} // namespace caliper_host::hwmon
