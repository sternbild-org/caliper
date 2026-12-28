// The three layer panels of the MNIST demo show one accepted result, its step and complete texts.
#include "runtime/interface_engine/ui_vm.h"
#include "../../support/interface_engine/mnist_panels.h"
#include "../../support/interface_engine/recording_backend.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using caliper_ui::test::read_text_file;
using caliper_ui::test::RecordingBackend;
using caliper_ui::test::set_evaluation_id;

TEST_CASE("ui_piece: Draw layer panels state the step of the shown result and keep the previous result") {
    struct Panel { const char* piece; const char* version; std::vector<std::pair<const char*, std::int64_t>> sources; };
    const Panel panels[] = {
        {"conv_layer_maps", "5", {{"eval_conv1", 21632}, {"eval_conv2", 36864}, {"eval_probs", 10}}},
        {"pool_and_channel_detail", "6", {{"eval_pool1", 9216}, {"eval_conv1", 21632}, {"eval_conv2", 36864},
                                            {"conv1_filters", 288}, {"eval_probs", 10}}},
        {"dense_layer_response", "6", {{"eval_conv1", 21632}, {"eval_conv2", 36864}, {"eval_pool1", 9216},
                                         {"eval_fc1", 128}, {"eval_fc1_pre", 128}, {"eval_fc2", 10}, {"eval_probs", 10}}},
    };
    const std::string accepted(32, 'a');
    for (const Panel& panel : panels) {
        CAPTURE(panel.piece);
        const auto path = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT)
            / "examples/mnist/pieces" / panel.piece / panel.version / "ui.luau";
        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(read_text_file(path)), vm.diagnostic().message);
        struct TextBackend final : RecordingBackend {
            std::vector<std::string> labels;
            void text(std::string_view t, bool, bool) override { labels.emplace_back(t); }
            void canvas_text(float, float, std::string_view t, std::uint32_t, bool) override { labels.emplace_back(t); }
        } backend;
        caliper_ui::UiFrameInput input;
        input.width = 900;
        input.height = 500;
        std::vector<double> row(795, 0.0);
        for (int i = 1; i <= 784; ++i) row[i] = (i % 7) * 0.1 - 0.1307;
        for (int c = 0; c < 10; ++c) row[785 + c] = c == 4 ? 0.9 : 0.1 / 9;
        input.tensors["eval_result"] = {{1, 795}, "f32", row};
        set_evaluation_id(input, "eval_result", accepted);
        for (const auto& [name, count] : panel.sources) {
            std::vector<double> values(static_cast<std::size_t>(count));
            for (std::size_t i = 0; i < values.size(); ++i) values[i] = std::sin(0.3 * static_cast<double>(i)) + 1.0;
            input.tensors[name] = {{count}, "f32", values};
            set_evaluation_id(input, name, accepted);
        }
        auto frame = [&]() {
            backend.labels.clear();
            ++input.frame;
            auto out = vm.frame(input, backend);
            REQUIRE_MESSAGE(out.ok(), out.error.message);
        };
        auto waiting = [&]() {
            return std::any_of(backend.labels.begin(), backend.labels.end(),
                               [](const std::string& t) { return t.find("waiting") != std::string::npos; });
        };
        input.props = {{"stroke", {{"updating", true}, {"missing", false}, {"filter", false}}}};
        input.cursor.live = true;
        std::set<std::string> reads;
        input.source_read = [&](std::string_view slot) { reads.emplace(slot); };
        auto shows = [&](std::string_view text) {
            return std::any_of(backend.labels.begin(), backend.labels.end(),
                               [&](const std::string& label) { return label.find(text) != std::string::npos; });
        };
        set_evaluation_id(input, "eval_result", accepted, {}, 10);
        for (const auto& [name, _] : panel.sources) set_evaluation_id(input, name, accepted, {}, 10);
        frame();
        CHECK(shows("Step 10"));
        CHECK(shows("max 2.00"));
        input.cursor.live = false;
        input.props["stroke"]["missing"] = true;
        frame();
        CHECK(shows("Previous result. Step 10"));
        CHECK(shows("No result at this step"));
        CHECK(shows("max 2.00"));
        CHECK_FALSE(waiting());
        if (std::string_view(panel.piece) == "pool_and_channel_detail") {
            CHECK(shows("Filter unavailable"));
            CHECK(reads.count("conv1_filters") == 0);
            input.props["stroke"]["filter"] = true;
            set_evaluation_id(input, "conv1_filters", "", {}, 18);
            frame();
            CHECK(shows("Filter step 18"));
            CHECK(shows("Previous result. Step 10"));
            CHECK(reads.count("conv1_filters") == 1);
        }
        set_evaluation_id(input, "eval_result", "");
        reads.clear();
        frame();
        CHECK(shows("No result at this step"));
        CHECK_FALSE(shows("max 2.00"));
        CHECK(reads.count("eval_conv1") == 0);
        // The page of the app window has no pen, and it shows the step as the app window does.
        set_evaluation_id(input, "eval_result", accepted, {}, 10);
        input.props = nlohmann::json::object();
        input.can_evaluate = false;
        input.app_evaluates = true;
        frame();
        CHECK(shows("Step 10"));
        CHECK_FALSE(shows("Previous result"));
        input.app_evaluates = false;
        frame();
        CHECK_FALSE(shows("Step 10"));
    }
}

TEST_CASE("ui_piece: dense_layer_response keeps the texts of a layer inside its card at each panel width") {
    const auto path = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT)
        / "examples/mnist/pieces/dense_layer_response/6/ui.luau";
    struct CardBackend final : RecordingBackend {
        struct Text { std::string card, text; float x, y, right; };
        float width = 0;
        bool in_flow = false, press = false;
        std::string card;
        float card_right = 0;
        std::vector<Text> texts;
        std::pair<float, float> avail_size() override { return {width, 500.0f}; }
        caliper_ui::UiCanvasInput canvas_begin(std::string_view id, float w, float h) override {
            auto in = RecordingBackend::canvas_begin(id, w, h);
            in_flow = id == "layer_flow";
            in.clicked.left = in_flow && press;
            return in;
        }
        std::string canvas_finish() override { return in_flow ? "card_conv2" : ""; }
        bool canvas_rect_filled_ex(float x, float, float w, float, std::uint32_t, const caliper_ui::UiCanvasFillOptions& opts,
                                   bool, std::string*) override {
            if (in_flow && !opts.id.empty()) {
                card = opts.id;
                card_right = x + w;
            }
            return true;
        }
        bool canvas_text_ex(float x, float y, std::string_view text, std::uint32_t,
                            const caliper_ui::UiCanvasTextOptions& opts, bool, std::string*) override {
            if (!in_flow) return true;
            const float right = x + canvas_text_size(text, opts).first;
            CHECK_MESSAGE(right <= std::min(card_right, width), card << ": " << text);
            for (const auto& other : texts)
                if (other.card == card && other.y == y) CHECK_MESSAGE(other.right <= x, other.text << " and " << text);
            texts.push_back({card, std::string(text), x, y, right});
            return true;
        }
    } backend;
    caliper_ui::UiVm vm;
    REQUIRE_MESSAGE(vm.load(read_text_file(path)), vm.diagnostic().message);
    caliper_ui::UiFrameInput input;
    input.tensors["eval_result"] = {{1, 795}, "f32", std::vector<double>(795, 0.0)};
    // The longest value: each unit is active, and one class has the full probability.
    input.tensors["eval_conv1"] = {{21632}, "f32", std::vector<double>(21632, 0.5)};
    input.tensors["eval_probs"] = {{10}, "f32", {0, 0, 0, 1, 0, 0, 0, 0, 0, 0}};
    input.tensors["eval_fc2"] = {{10}, "f32", {-1.0, 0.2, 0.5, 3.1, -0.4, 0.1, -0.8, 0.7, -0.2, 0.0}};
    for (const auto& [slot, _] : input.tensors) set_evaluation_id(input, slot, std::string(32, 'a'));
    for (const float width : {160.0f, 230.0f, 330.0f, 900.0f}) {
        CAPTURE(width);
        backend.width = width;
        // A piece reads the card under the pointer from the frame before.
        caliper_ui::UiFrameResult out;
        for (const bool press : {false, true}) {
            backend.press = press;
            backend.texts.clear();
            ++input.frame;
            out = vm.frame(input, backend);
            REQUIRE_MESSAGE(out.ok(), out.error.message);
        }
        std::set<std::string> shown;
        for (const auto& text : backend.texts) shown.insert(text.card + " " + text.text);
        for (const char* text : {"card_conv1 act 100%", "card_pool1 act 0%", "card_fc2 p 100%"})
            CHECK_MESSAGE(shown.count(text), text);
        // The narrowest panel has no room for the shapes.
        for (const char* text : {"card_conv1 32x26x26", "card_conv2 64x24x24", "card_pool1 64x12x12", "card_fc1 128"})
            CHECK_MESSAGE(shown.count(text) == (width > 200 ? 1 : 0), text);
        REQUIRE(out.state_writes.size() == 1);
        CHECK(out.state_writes[0].id == "selected_layer");
        CHECK(out.state_writes[0].value == "conv2");
    }
}

TEST_CASE("ui_piece: dense_layer_response resets fc2 flow card to p 0% after Clear") {
    const auto path = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT)
        / "examples/mnist/pieces/dense_layer_response/6/ui.luau";
    caliper_ui::UiVm vm;
    REQUIRE_MESSAGE(vm.load(read_text_file(path)), vm.diagnostic().message);

    struct FlowBackend final : RecordingBackend {
        std::vector<std::string> labels;
        void text(std::string_view t, bool, bool) override { labels.emplace_back(t); }
        void canvas_text(float, float, std::string_view t, std::uint32_t, bool) override { labels.emplace_back(t); }
    } backend;

    caliper_ui::UiFrameInput input;
    input.width = 900;
    input.height = 500;
    std::vector<double> row(795, 0.0);
    for (int i = 1; i <= 784; ++i) row[i] = (i % 7) * 0.1 - 0.1307;
    input.tensors["eval_result"] = {{1, 795}, "f32", row};
    input.tensors["eval_conv1"] = {{21632}, "f32", std::vector<double>(21632, 0.5)};
    input.tensors["eval_conv2"] = {{36864}, "f32", std::vector<double>(36864, 0.5)};
    input.tensors["eval_pool1"] = {{9216}, "f32", std::vector<double>(9216, 0.5)};
    input.tensors["eval_fc1"] = {{128}, "f32", std::vector<double>(128, 0.5)};
    input.tensors["eval_fc1_pre"] = {{128}, "f32", std::vector<double>(128, 0.5)};
    input.tensors["eval_fc2"] = {{10}, "f32", {-1.0, 0.2, 0.5, 3.1, -0.4, 0.1, -0.8, 0.7, -0.2, 0.0}};
    input.tensors["eval_probs"] = {{10}, "f32", {0.02, 0.03, 0.05, 0.34, 0.04, 0.06, 0.02, 0.20, 0.12, 0.12}};

    auto frame = [&]() {
        backend.labels.clear();
        ++input.frame;
        auto out = vm.frame(input, backend);
        REQUIRE_MESSAGE(out.ok(), out.error.message);
    };
    auto shows = [&](std::string_view exact) {
        return std::any_of(backend.labels.begin(), backend.labels.end(),
                           [&](const std::string& label) { return label == exact; });
    };

    const std::string accepted(32, 'a');
    for (const auto& [slot, _] : input.tensors) set_evaluation_id(input, slot, accepted);
    frame();
    CHECK(shows("p 34%"));

    // Clear leaves no accepted result: the fc2 flow card must reset to p 0% in the same frame.
    set_evaluation_id(input, "eval_result", "");
    frame();
    CHECK_FALSE(shows("p 34%"));
    CHECK(shows("p 0%"));
}
