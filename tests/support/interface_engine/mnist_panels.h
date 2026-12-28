// The sources and properties that the run gives to the panels of the MNIST demo.
#pragma once

#include "runtime/interface_engine/ui_frame.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace caliper_ui::test {

inline std::string read_text_file(const std::filesystem::path& path) {
    std::ifstream fh(path, std::ios::binary);
    if (!fh)
        return {};
    std::ostringstream ss;
    ss << fh.rdbuf();
    return ss.str();
}

inline void set_evaluation_id(caliper_ui::UiFrameInput& input, const std::string& slot,
                              std::string id, std::string parent = {}, std::optional<std::int64_t> step = {}) {
    auto it = std::find_if(input.bound_sources.begin(), input.bound_sources.end(),
                           [&](const auto& source) { return source.slot == slot; });
    caliper::BoundSource status{slot, slot, caliper::SourceState::ready, step, true, false,
                                std::move(id), std::move(parent)};
    if (it == input.bound_sources.end()) input.bound_sources.push_back(std::move(status));
    else *it = std::move(status);
}

// A scores reply for a request: the clean row and one row for each square origin, with the tag of the request.
inline caliper_ui::UiTensorData scores_reply_for(
    const caliper_ui::UiCommandCall& command, std::int64_t step, int predicted, std::uint64_t generation) {
    const int size = command.args.at("expand").at("occlude").at("size").get<int>();
    const int side = 29 - size;
    const int rows = 1 + side * side;
    std::vector<double> values(static_cast<std::size_t>(rows) * 12, 0.0);
    for (int row = 0; row < rows; ++row) {
        const std::size_t base = static_cast<std::size_t>(row) * 12;
        values[base] = command.args.at("tag").get<double>();
        values[base + 1] = static_cast<double>(step);
        const double keep = row == 0 ? 0.9 : 0.9 - 0.5 * row / rows;
        for (int c = 0; c < 10; ++c)
            values[base + 2 + c] = std::log(c == predicted ? keep : (1.0 - keep) / 9.0);
    }
    return {{static_cast<std::int64_t>(rows), 12}, "f32", std::move(values), false, generation};
}

// What stroke::Controller gives the pad of the app window, with the changes of one test.
inline nlohmann::json pen_props(const nlohmann::json& changes) {
    nlohmann::json pen = {{"epoch", 1}, {"revision", 0}, {"gesture", 0}, {"square", 3}, {"submitted", 0},
                          {"pixels", std::vector<float>(784)}, {"request_full", false}, {"connected", true},
                          {"updating", false}, {"missing", false}, {"serial", 0}, {"rasters", nlohmann::json::array()},
                          {"strokes", nlohmann::json::array()}, {"input", nlohmann::json::array()}};
    pen.update(changes);
    return pen;
}

}  // namespace caliper_ui::test
