#pragma once
#include <cstdlib>
#include <string>
namespace mnist {
inline std::string read_env(const char* name) {
    char* value = nullptr;
    size_t len = 0;
    if (_dupenv_s(&value, &len, name) != 0 || !value) return {};
    std::string out(value);
    std::free(value);
    return out;
}
inline std::string profile_home() { return read_env("USERPROFILE"); }
}  // namespace mnist
