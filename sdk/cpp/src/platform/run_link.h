#pragma once
#include <filesystem>
#include <string>

namespace caliper::detail {
std::string read_env_var(const char* name);
// Only a temporary name collision calls for another attempt. Every other
// failure leaves the last published URL in place.
enum class LinkResult { published, collision, failed };
LinkResult publish_link(const std::filesystem::path& tmp, const std::filesystem::path& target,
                        const std::string& line, std::string* err);
}
