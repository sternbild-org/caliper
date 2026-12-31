#include "core/platform/feed_hwmon_linux.h"

#include "protocol/base/machine_budget.h"

#include <algorithm>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

namespace caliper_host::hwmon {
namespace fs = std::filesystem;

std::optional<float> fan_speed(const fs::path& input) {
    // A stopped fan can report zero rpm. The optional fault flag, when
    // present, must confirm a good reading even for a nonzero speed.
    std::string text;
    if (!std::getline(std::ifstream(input), text)) return {};
    const auto rpm = parse_linux_memory_value(text);
    if (!rpm) return {};

    const auto name = input.filename().string();
    const auto fault = input.parent_path() / (name.substr(0, name.rfind('_')) + "_fault");
    std::error_code error;
    if (fs::exists(fault, error)) {
        if (!std::getline(std::ifstream(fault), text) || parse_linux_memory_value(text) != 0) return {};
    }
    if (error) return {};
    return static_cast<float>(*rpm);
}

fs::path find_fan(const fs::path& root) {
    std::vector<fs::path> inputs;
    std::error_code error;
    for (fs::directory_iterator chip(root, error), end; chip != end; chip.increment(error)) {
        std::error_code entry_error;
        for (fs::directory_iterator entry(chip->path(), entry_error); entry != end; entry.increment(entry_error)) {
            // Linux hwmon names a tachometer fanN_input. Other inputs can
            // measure temperatures or voltages on the same chip.
            const auto name = entry->path().filename().string();
            if (name.rfind("fan", 0) != 0) continue;
            const auto suffix = name.find_first_not_of("0123456789", 3);
            if (suffix == std::string::npos || suffix == 3) continue;
            if (name.substr(suffix) == "_input") inputs.push_back(entry->path());
        }
    }
    // Directory order can change. Select the first readable input by path.
    std::sort(inputs.begin(), inputs.end());
    for (const auto& input : inputs) if (fan_speed(input)) return input;
    return {};
}

} // namespace caliper_host::hwmon
