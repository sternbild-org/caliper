#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace caliper_test {
void linked_instrument(const std::filesystem::path& temp, const std::filesystem::path& user);
std::vector<std::string> linked_blueprints(const std::filesystem::path& temp, const std::filesystem::path& dir);
}
