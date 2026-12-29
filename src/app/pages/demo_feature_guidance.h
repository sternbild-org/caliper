// Format the Python feature guidance for a built-in demo.
// The caller supplies the ordered values. No missing features gives an empty message.
#pragma once

#include <string>
#include <vector>

namespace caliper_host {

std::string join_demo_fields(const std::vector<std::string>& items, const char* sep);
std::string demo_missing_feature_message(const std::string& title,
                                         const std::vector<std::string>& missing_features);

}  // namespace caliper_host
