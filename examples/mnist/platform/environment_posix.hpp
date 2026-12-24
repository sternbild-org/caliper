#pragma once
#include <cstdlib>
#include <string>
namespace mnist {
inline std::string read_env(const char* name) {
    const char* value = std::getenv(name);
    return value ? std::string(value) : std::string();
}
inline std::string profile_home() { return {}; }
}  // namespace mnist
