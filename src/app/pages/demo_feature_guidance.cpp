// Keep the setup command in the same order as the feature names.
#include "app/pages/demo_feature_guidance.h"
#include "cli/usage_gen.h"

namespace caliper_host {

std::string join_demo_fields(const std::vector<std::string>& items, const char* sep) {
    std::string out;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) out += sep;
        out += items[i];
    }
    return out;
}

std::string demo_missing_feature_message(const std::string& title,
                                         const std::vector<std::string>& missing_features) {
    if (missing_features.empty()) return {};
    if (missing_features.size() == 1) {
        const std::string& f = missing_features.front();
        if (f == "examples")
            return title + " requires PyTorch, torchvision, and Caliper Py with caliper.finish in the selected Python. "
                   "Reinstall Caliper Py and the Examples feature with " + kSetupPrefix + f + ".";
        return title + " requires the " + f + " Python feature (" + kSetupPrefix + f + ")";
    }
    return title + " requires Python features: " + join_demo_fields(missing_features, ", ") +
           " (" + kSetupPrefix + join_demo_fields(missing_features, " ") + ")";
}

}  // namespace caliper_host
