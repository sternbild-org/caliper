// The Stroke Evidence panel shows the scores of the shown input, its target class and complete texts.
#include "runtime/interface_engine/ui_vm.h"
#include "../../support/interface_engine/mnist_panels.h"
#include "../../support/interface_engine/recording_backend.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using caliper_ui::test::read_text_file;
using caliper_ui::test::RecordingBackend;
using caliper_ui::test::scores_reply_for;
using caliper_ui::test::set_evaluation_id;

TEST_CASE("ui_piece: Stroke Evidence shows retained scores and pins a target on a held cursor") {
    const auto path = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT)
        / "examples/mnist/pieces/stroke_evidence/6/ui.luau";
    caliper_ui::UiVm vm;
    REQUIRE_MESSAGE(vm.load(read_text_file(path)), vm.diagnostic().message);
    struct EvidenceBackend final : RecordingBackend {
        std::string surface;
        std::vector<std::string> labels;
        std::vector<std::uint32_t> map;
        int square = 0;
        int square_click = 0;
        bool disabled = false;
        bool progress = false;
        bool pin = false;
        void disabled_begin(bool value) override { disabled = value; }
        std::pair<int, bool> segmented(std::string_view label, int current, const std::vector<std::string>&) override {
            if (label == "Square") {
                square = current;
                if (square_click) return {square_click, true};
            }
            return {current, false};
        }
        caliper_ui::UiCanvasInput canvas_begin(std::string_view id, float w, float h) override {
            surface = id;
            return RecordingBackend::canvas_begin(id, w, h);
        }
        caliper_ui::UiCanvasLocalPointer canvas_local_pointer() const override {
            caliper_ui::UiCanvasLocalPointer pointer;
            if (pin && surface == "bars") {
                pointer.clicked = true;
                pointer.x = 1;
            }
            return pointer;
        }
        void text(std::string_view t, bool, bool) override { labels.emplace_back(t); }
        void canvas_text(float, float, std::string_view t, std::uint32_t, bool) override { labels.emplace_back(t); }
        void canvas_rect_filled(float, float, float, float h, std::uint32_t) override {
            if (surface == "header" && h == 2) progress = true;
        }
        void canvas_image(float, float, float, float, int w, int h, const std::uint32_t* rgba, bool) override {
            if (surface == "evidence" && w == 23 && h == 23) map.assign(rgba, rgba + w * h);
        }
    } backend;
    caliper_ui::UiFrameInput input;
    input.width = 480;
    input.height = 620;
    input.cursor.live = true;
    const std::string full_id(32, 'a'), scores_id(32, 'b'), other_id(32, 'c');
    input.states = {{"square_size", 6}};
    input.props = {{"stroke", {{"updating", true}, {"missing", false}}}};
    auto& pen = input.props["stroke"];
    auto frame = [&]() {
        backend.labels.clear();
        backend.map.clear();
        backend.progress = false;
        ++input.frame;
        auto out = vm.frame(input, backend);
        REQUIRE_MESSAGE(out.ok(), out.error.message);
        for (const auto& write : out.state_writes) input.states[write.id] = write.value;
        return out;
    };
    auto shows = [&](std::string_view needle) {
        return std::any_of(backend.labels.begin(), backend.labels.end(),
                           [&](const std::string& label) { return label.find(needle) != std::string::npos; });
    };
    CHECK(frame().commands.empty());
    CHECK(shows("Waiting for evidence"));
    CHECK(backend.map.empty());

    // The class probabilities of the full result give the prediction, and the scores reply gives the map.
    std::vector<double> full(795, 0.0);
    full[785 + 3] = 0.9;
    full[785 + 7] = 0.1;
    input.tensors["eval_result"] = {{1, 795}, "f32", std::move(full)};
    set_evaluation_id(input, "eval_result", full_id, {}, 10);
    caliper_ui::UiCommandCall scores;
    scores.args = {{"tag", 5}, {"expand", {{"occlude", {{"size", 6}}}}}};
    input.tensors["eval_reply"] = scores_reply_for(scores, 14, 3, 1);
    set_evaluation_id(input, "eval_reply", scores_id, full_id, 14);
    CHECK(frame().commands.empty());
    CHECK(shows("Step 14"));
    CHECK(shows("3   90.0%"));
    CHECK(backend.progress);
    REQUIRE(backend.map.size() == 23 * 23);
    const auto old_map = backend.map;

    backend.square_click = 2;
    CHECK(frame().commands.empty());
    CHECK(input.states.at("square_size") == 3);
    CHECK(backend.map == old_map);
    pen["missing"] = true;
    input.cursor.live = false;
    backend.pin = true;
    const auto held = frame();
    CHECK(held.commands.empty());
    CHECK(backend.disabled);
    CHECK(backend.square == 4);
    REQUIRE(held.state_writes.size() == 1);
    CHECK(held.state_writes.front().id == "target_class");
    CHECK(held.state_writes.front().value == 0);
    CHECK(shows("Target 0 pinned"));
    CHECK(shows("No result at this step"));
    CHECK(shows("Step 14"));
    REQUIRE(backend.map.size() == old_map.size());
    CHECK(backend.map != old_map);

    // A reply for another input is not a result of the shown input.
    backend.pin = false;
    set_evaluation_id(input, "eval_reply", scores_id, other_id, 14);
    CHECK(frame().commands.empty());
    CHECK(backend.map.empty());
    CHECK(shows("No result at this step"));
}

TEST_CASE("ui_piece: the head of Stroke Evidence shows the probability and the step at each panel width") {
    const auto path = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT)
        / "examples/mnist/pieces/stroke_evidence/6/ui.luau";
    caliper_ui::UiVm vm;
    REQUIRE_MESSAGE(vm.load(read_text_file(path)), vm.diagnostic().message);
    struct HeadBackend final : RecordingBackend {
        struct Text { std::string text; float left, top, right, bottom; };
        float width = 0, head_w = 0, head_h = 0;
        std::vector<Text> texts;
        bool in_head = false;
        std::pair<float, float> avail_size() override { return {width, 500.0f}; }
        caliper_ui::UiCanvasInput canvas_begin(std::string_view id, float w, float h) override {
            in_head = id == "header";
            if (in_head) head_w = w, head_h = h;
            return RecordingBackend::canvas_begin(id, w, h);
        }
        bool canvas_text_ex(float x, float y, std::string_view text, std::uint32_t,
                            const caliper_ui::UiCanvasTextOptions& opts, bool, std::string*) override {
            if (!in_head) return true;
            const auto [w, h] = canvas_text_size(text, opts);
            const Text at{std::string(text), x - w * opts.align_x, y - h * opts.align_y,
                          x + w * (1 - opts.align_x), y + h * (1 - opts.align_y)};
            CHECK_MESSAGE((at.left >= 0 && at.top >= 0 && at.right <= std::min(head_w, width) && at.bottom <= head_h), text);
            for (const auto& other : texts)
                CHECK_MESSAGE((at.right <= other.left || other.right <= at.left ||
                               at.bottom <= other.top || other.bottom <= at.top), other.text << " and " << text);
            texts.push_back(at);
            return true;
        }
    } backend;
    caliper_ui::UiFrameInput input;
    input.states = {{"target_class", 7}};
    std::vector<double> full(795, 0.0);
    full[785 + 7] = 1.0;
    input.tensors["eval_result"] = {{1, 795}, "f32", std::move(full)};
    set_evaluation_id(input, "eval_result", std::string(32, 'a'), {}, 400);
    caliper_ui::UiCommandCall scores;
    scores.args = {{"tag", 5}, {"expand", {{"occlude", {{"size", 6}}}}}};
    input.tensors["eval_reply"] = scores_reply_for(scores, 400, 7, 1);
    set_evaluation_id(input, "eval_reply", std::string(32, 'b'), std::string(32, 'a'), 400);
    for (const float width : {120.0f, 190.0f, 220.0f, 480.0f}) {
        CAPTURE(width);
        backend.width = width;
        backend.texts.clear();
        ++input.frame;
        const auto out = vm.frame(input, backend);
        REQUIRE_MESSAGE(out.ok(), out.error.message);
        // The narrowest head shows the step without the size of the square, which the selector above it shows.
        const bool short_texts = width < 130;
        for (const char* text : {"7   100.0%", short_texts ? "Step 400" : "Step 400   6 px",
                                 short_texts ? "Target 7" : "Target 7 pinned"})
            CHECK_MESSAGE(std::any_of(backend.texts.begin(), backend.texts.end(),
                                      [&](const auto& shown) { return shown.text == text; }), text);
    }
}

TEST_CASE("ui_piece: an empty Stroke Evidence panel names the place to draw") {
    const auto path = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT)
        / "examples/mnist/pieces/stroke_evidence/6/ui.luau";
    caliper_ui::UiVm vm;
    REQUIRE_MESSAGE(vm.load(read_text_file(path)), vm.diagnostic().message);
    struct EmptyBackend final : RecordingBackend {
        std::map<std::string, std::string> texts;
        std::string surface;
        float width = 0, canvas_w = 0, canvas_h = 0;
        std::pair<float, float> avail_size() override { return {width, 620.0f}; }
        caliper_ui::UiCanvasInput canvas_begin(std::string_view id, float w, float h) override {
            surface = id, canvas_w = w, canvas_h = h;
            return RecordingBackend::canvas_begin(id, w, h);
        }
        bool canvas_text_ex(float x, float y, std::string_view text, std::uint32_t,
                            const caliper_ui::UiCanvasTextOptions& opts, bool, std::string*) override {
            const auto [w, h] = canvas_text_size(text, opts);
            const float left = x - w * opts.align_x, top = y - h * opts.align_y;
            CHECK_MESSAGE((left >= 0 && top >= 0 && left + w <= canvas_w && top + h <= canvas_h), surface << ": " << text);
            auto& all = texts[surface];
            all += (all.empty() ? "" : " ") + std::string(text);
            return true;
        }
    } backend;
    caliper_ui::UiFrameInput input;
    input.cursor.live = true;
    // The head and the square wrap the text in a narrow panel, thus it stays complete.
    for (const float width : {160.0f, 480.0f}) {
        for (const bool evaluates : {true, false}) {
            CAPTURE(width);
            CAPTURE(evaluates);
            backend.width = width;
            backend.texts.clear();
            input.can_evaluate = evaluates;
            ++input.frame;
            const auto out = vm.frame(input, backend);
            REQUIRE_MESSAGE(out.ok(), out.error.message);
            const std::string text = evaluates ? "Draw a digit in Digit Canvas" : "Read-only view: model evaluation is unavailable.";
            CHECK(backend.texts["header"] == text);
            CHECK(backend.texts["evidence"] == text);
        }
    }
}
