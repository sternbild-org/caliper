#pragma once
// The Stroke Evidence instrument for tests, and the packets that a model sends for it: a full result of one digit and the
// occlusion scores that belong to a full result.
#include "runtime/blueprint_runtime/tests/blueprint_test_data.h"
#include "runtime/blueprint_runtime/tests/exemplar_test_support.h"

#include <core/session/evaluation_frame.h>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace stroke_test {

namespace cb = caliper_builder;
using nlohmann::json;

inline std::string id(char c) { return std::string(32, c); }

inline std::string instrument_text() {
    return exemplar_test::read_text_file(
        CALIPER_EXAMPLES_DIR "/mnist/instruments/stroke_evidence/stroke_evidence.blueprint.toml");
}

inline cb::blueprint::Blueprint instrument(bool live = false) {
    auto bp = blueprint_test::parse(instrument_text());
    if (!live) {
        // Keep the published Part 3 programs and two-lane bindings in the
        // original fixtures even when the demo selects the new pieces.
        const std::map<std::string, std::pair<std::uint32_t, std::string>> pins{
            {"digit_draw_pad", {5, "sha256:9c2b24b220feba39acf6761d71fd44afe48fa52076b2ddf47d2f7e626afc5261"}},
            {"conv_layer_maps", {3, "sha256:520527993219fdfe2f8db824f7860acda8e012c37bcae48fa1cf759732d95e25"}},
            {"pool_and_channel_detail", {3, "sha256:0e1bd2297855f9c96f8976d4a6efa9ff316be29fcbed89a88e41ab8342f9abee"}},
            {"dense_layer_response", {3, "sha256:1c5d9dcbe6d55a45fa1c98000850963951e2fe41b0ad8092a193334d64a95f4c"}},
            {"stroke_evidence", {2, "sha256:062b79a098aaad40b090795ffb196d64407b48fbafc0469e7e3e5f665fbf2631"}}};
        for (auto& program : bp.programs) {
            auto& piece = *program.piece;
            const auto& pin = pins.at(piece.name);
            piece.version = pin.first;
            piece.hash = pin.second;
        }
        for (auto& panel : bp.panels) panel.bind.erase("eval_reply_legacy");
        bp.sources.erase(std::remove_if(bp.sources.begin(), bp.sources.end(), [](const auto& source) {
            return source.id == "eval_reply_legacy";
        }), bp.sources.end());
        for (auto& source : bp.sources)
            if (source.id == "eval_reply") source.catalog = "live:eval.reply.evidence";
    }
    cb::scope_evaluation_sources(bp, "workspace", "stroke_evidence", 1);
    return bp;
}

inline cb::TensorData packed(json header, const std::vector<float>& values) {
    header["format"] = "instrument_eval/1";
    const auto bytes = header.dump();
    std::vector<float> data{static_cast<float>(bytes.size())};
    data.insert(data.end(), bytes.begin(), bytes.end());
    data.insert(data.end(), values.begin(), values.end());
    return blueprint_test::f32("", "", {1, static_cast<std::int64_t>(data.size())}, data).tensor;
}

inline cb::TensorData full(const std::string& name, int step, float activation, const std::vector<float>& input,
                    bool bad_shape = false, int square = 0, bool bad_probability = false) {
    json views = json::array({
        {"input", {28, 28}}, {"classification", {1, 795}}, {"probs", {1, 10}},
        {"conv1.act", {32, 26, 26}}, {"conv2.act", {64, 24, 24}}, {"dropout1.act", {64, 12, 12}},
        {"fc1.act", {1, 128}}, {"dropout2.act", {1, 128}}, {"fc2.act", {1, 10}}});
    if (bad_shape) views[4][1] = {24, 24, 64};
    std::vector<float> values(784 + 795 + 10 + 32*26*26 + 64*24*24 + 64*12*12 + 256 + 10,
                              activation);
    if (!input.empty()) {
        REQUIRE(input.size() == 784);
        std::copy(input.begin(), input.end(), values.begin());
        std::copy(input.begin(), input.end(), values.begin() + 785);
    }
    values[784] = static_cast<float>(step);
    std::fill_n(values.begin() + 784 + 785, 20, 0.1f);
    if (square) {
        const int rows = 1 + (29 - square) * (29 - square);
        views.push_back({"occlusion", {rows, 12}});
        for (int r = 0; r < rows; ++r) {
            values.push_back(1);
            values.push_back(static_cast<float>(step));
            values.insert(values.end(), 10, -2.302585f);
        }
        if (bad_probability) values.back() = 0;
    }
    return packed({{"single", true}, {"id", name}, {"step", step}, {"views", views}}, values);
}

inline cb::TensorData full(char name, int step, bool bad_shape = false, const std::vector<float>& input = {}) {
    return full(id(name), step, static_cast<float>(name - 'a'), input, bad_shape);
}

inline cb::TensorData scores(const std::string& name, const std::string& parent, int step, int square, float first_occluded,
                      float tag = 1) {
    const int rows = 1 + (29 - square) * (29 - square);
    std::vector<float> values(rows * 12, -2.302585f);
    for (int r = 0; r < rows; ++r) {
        values[r * 12] = tag;
        values[r * 12 + 1] = static_cast<float>(step);
    }
    values[12 + 2] = first_occluded;
    return packed({{"id", name}, {"parent", parent}, {"step", step},
                   {"views", json::array({{"reply", {rows, 12}}})}}, values);
}

inline cb::TensorData scores(char name, char parent, int step, bool bad_row = false) {
    return scores(id(name), id(parent), step, 6, bad_row ? std::numeric_limits<float>::quiet_NaN() : -2.302585f);
}

}  // namespace stroke_test
