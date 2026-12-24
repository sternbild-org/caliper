#pragma once
// Arguments for panel.create in the session and runtime tests. The caller owns the
// JSON value. This helper has no shared state and leaves validation to the command.
#include <nlohmann/json.hpp>

#include <string>

namespace caliper_test {

inline nlohmann::json panel_args(const std::string& id, const std::string& kind, const nlohmann::json& bindings) {
    return {{"id", id}, {"primitive", kind}, {"bind", bindings}};
}

}  // namespace caliper_test
