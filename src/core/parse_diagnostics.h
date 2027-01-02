// The file readers share the explanation of a parse failure. Each caller
// supplies its code and location. These functions keep no state.
#pragma once

#include <string>
#include <string_view>

namespace caliper::parse_diagnostics {

inline std::string invalid_toml(std::string_view subject, std::string_view reason) {
    return std::string(subject) + " is not valid TOML: " + std::string(reason) + ".";
}

inline std::string invalid_manifest(std::string_view reason) {
    return invalid_toml("The manifest", reason);
}

inline std::string too_deep(std::string_view subject) {
    return std::string(subject) + " is nested too deeply";
}

}  // namespace caliper::parse_diagnostics
