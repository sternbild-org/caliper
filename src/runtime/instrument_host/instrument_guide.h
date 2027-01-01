#pragma once
// The demo scan and the instrument loader read the same optional blueprint guide.
#include "runtime/instrument_host/instrument_manifest.h"

#include <toml++/toml.hpp>
#include <utility>

namespace caliper_host {

inline std::optional<InstrumentGuide> instrument_guide(const toml::table& root, const std::string& name) {
    // An incomplete guide cannot explain the instrument, but the blueprint can still open.
    const auto guide = root["guide"];
    auto question = guide["question"].value_or(std::string{});
    auto instruction = guide["instruction"].value_or(std::string{});
    if (question.empty() || instruction.empty()) return std::nullopt;
    return InstrumentGuide{name, std::move(question), std::move(instruction)};
}

}  // namespace caliper_host
