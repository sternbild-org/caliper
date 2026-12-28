// The Digit Occlusion panels scan every position of the cover and keep the last complete map until the next one is complete.
#include "runtime/interface_engine/ui_colormap.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_piece_check.h"
#include "runtime/interface_engine/ui_vector.h"
#include "runtime/interface_engine/ui_vm.h"
#include "../../support/interface_engine/headless_vector_backend.h"
#include "../../support/interface_engine/imgui_error_counter.h"
#include "../../support/interface_engine/mnist_panels.h"
#include "../../support/interface_engine/piece_display.h"
#include "../../support/interface_engine/recording_backend.h"

#include <doctest/doctest.h>
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using caliper_ui::test::HeadlessVectorBackend;
using caliper_ui::test::ImGuiErrorCounter;
using caliper_ui::test::PieceDisplay;
using caliper_ui::test::read_text_file;
using caliper_ui::test::RecordedCall;
using caliper_ui::test::RecordingBackend;

TEST_CASE("ui_piece: MNIST occlusion map labels its range and recolors the same scores") {
    const auto path = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT)
        / "examples/mnist/pieces/mnist_transform_probe/10/ui.luau";
    caliper_ui::UiVm vm;
    REQUIRE_MESSAGE(vm.load(read_text_file(path)), vm.diagnostic().message);

    struct MapBackend final : RecordingBackend {
        std::vector<std::string> labels;
        std::vector<std::uint32_t> colors;
        int palette = 1;
        int map_mode = 1;

        std::pair<int, bool> combo(std::string_view label, int current, const std::vector<std::string>&) override {
            if (label == "Colormap") return {palette, palette != current};
            return {current, false};
        }

        std::pair<int, bool> segmented(std::string_view label, int current, const std::vector<std::string>&) override {
            if (label == "Map") return {map_mode, map_mode != current};
            return {current, false};
        }

        void canvas_text(float, float, std::string_view text, std::uint32_t, bool) override {
            labels.emplace_back(text);
        }

        void canvas_image(float, float, float, float, int w, int h, const std::uint32_t* rgba, bool) override {
            if (w != 28 || h != 28) colors.assign(rgba, rgba + w * h);
        }
    } backend;

    caliper_ui::UiFrameInput input;
    input.width = 640;
    input.height = 600;
    input.step = 12;
    input.cursor.step = input.cursor.latest = 12;
    input.states = {{"cover_index", 3}};
    for (int page = 0; page < 8; ++page)
        input.tensors["images_" + std::to_string(page)] = {{64, 784}, "f32", std::vector<double>(64 * 784, 0.25)};
    input.tensors["labels"] = {{1}, "f32", {7}};

    auto frame = [&]() {
        backend.labels.clear();
        backend.colors.clear();
        ++input.frame;
        auto out = vm.frame(input, backend);
        REQUIRE_MESSAGE(out.ok(), out.error.message);
        for (const auto& write : out.state_writes) input.states[write.id] = write.value;
        return out;
    };
    auto displays = [&](std::string_view label) {
        return std::any_of(backend.labels.begin(), backend.labels.end(), [&](const auto& entry) { return entry == label; });
    };
    auto color_at = [](std::string_view name, double position) {
        std::uint32_t color = 0;
        REQUIRE(caliper_ui::evaluate_ui_colormap(name, position, &color));
        return color;
    };
    auto request = frame();
    std::uint64_t generation = 0;
    constexpr int positions = 23 * 23;
    for (int sent = 0; sent < positions;) {
        REQUIRE(request.commands.size() == 1);
        const auto& bytes = *request.commands[0].buffers.at("values");
        const std::size_t rows = bytes.size() / (784 * sizeof(float));
        REQUIRE(rows == static_cast<std::size_t>(std::min(32, positions - sent)));
        std::vector<double> values(rows * 795, 0.0);
        for (std::size_t row = 0; row < rows; ++row) {
            const std::size_t offset = row * 795;
            values[offset] = 12;
            for (std::size_t pixel = 0; pixel < 784; ++pixel) {
                float value;
                std::memcpy(&value, bytes.data() + (row * 784 + pixel) * sizeof(float), sizeof(float));
                values[offset + 1 + pixel] = value;
            }
            const double probability = (sent + row) % 2 == 0 ? 0.984375 : 0.98828125;
            values[offset + 785 + 7] = probability;
            values[offset + 785 + 8] = 1.0 - probability;
        }
        sent += static_cast<int>(rows);
        input.tensors["eval_result"] = {{static_cast<std::int64_t>(rows), 795}, "f32", std::move(values), false,
                                        ++generation};
        request = frame();
        if (sent < positions) CHECK(backend.colors.empty());
    }
    CHECK(input.states.at("completed") == positions);
    CHECK(displays("0.984375"));
    CHECK(displays("0.98828125"));
    REQUIRE(backend.colors.size() == positions);
    const auto viridis = backend.colors;
    const std::set<std::uint32_t> viridis_ends{color_at("viridis", 0.0), color_at("viridis", 1.0)};
    CHECK(std::set<std::uint32_t>(viridis.begin(), viridis.end()) == viridis_ends);

    backend.palette = 3;
    CHECK(frame().commands.empty());
    CHECK(backend.colors != viridis);
    CHECK(displays("0.984375"));
    CHECK(displays("0.98828125"));

    // A window that cannot evaluate has no reply. It draws the same map from the state of this one.
    const auto magma = backend.colors;
    const auto labels = backend.labels;
    const auto record = input.states.at("shown_map");
    CHECK(record.size() == 2 + 23);
    input.tensors.erase("eval_result");
    input.can_evaluate = false;
    input.app_evaluates = true;
    REQUIRE(vm.load(read_text_file(path)));
    backend.palette = 1;
    frame();
    CHECK(backend.colors == viridis);
    backend.palette = 3;
    CHECK(frame().commands.empty());
    CHECK(backend.colors == magma);
    CHECK(backend.labels == labels);
    // The next scan of the app window has its progress beside the map.
    input.states["completed"] = 64;
    frame();
    CHECK(displays("64/529"));
    CHECK(backend.colors == magma);
    input.states["completed"] = positions;
    // Every client can write a state. A record of another form changes nothing, and the map belongs to its run.
    for (const auto& [index, text] : std::vector<std::pair<int, std::string>>{
             {1, ""}, {1, "2 0 7 6 6"}, {1, "2 0 7 1 1 12"}, {1, "2 0 12 6 6 12"}, {24, "x"}}) {
        input.states["shown_map"] = record;
        input.states["shown_map"][1] = "2 0 7 6 6 12";
        input.states["shown_map"][index] = text;
        frame();
        CHECK(backend.colors == magma);
    }
    input.states["shown_map"] = record;
    input.run = "second";
    frame();
    CHECK(backend.colors.empty());
}

TEST_CASE("ui_piece: MNIST probe rejects an older model step after the cover scan restarts") {
    const auto path = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT)
        / "examples/mnist/pieces/mnist_transform_probe/10/ui.luau";
    caliper_ui::UiVm vm;
    REQUIRE_MESSAGE(vm.load(read_text_file(path)), vm.diagnostic().message);
    HeadlessVectorBackend backend;
    caliper_ui::UiFrameInput input;
    input.width = 640;
    input.height = 600;
    // The largest free cover, 27 by 27 pixels, has four positions, which one request holds.
    constexpr int positions = 4;
    input.states = {{"probe_method", "occlusion"}, {"cover_index", 0}, {"cover_width", 27}, {"cover_height", 27}};
    for (int page = 0; page < 8; ++page)
        input.tensors["images_" + std::to_string(page)] =
            {{64, 784}, "f32", std::vector<double>(64 * 784, 0.25)};
    input.tensors["labels"] = {{1}, "f32", {7}};

    auto model_update = [&](std::int64_t step, std::uint64_t generation) {
        input.step = step;
        input.cursor.step = input.cursor.latest = step;
        input.cursor.has_history = true;
        input.tensors["loss"] = {{}, "f32", {0.5}, false, generation};
        input.series["loss"] = {{static_cast<double>(step - 1)}, {0.5}};
    };
    auto frame = [&]() {
        ++input.frame;
        auto out = vm.frame(input, backend);
        REQUIRE_MESSAGE(out.ok(), out.error.message);
        for (const auto& write : out.state_writes) input.states[write.id] = write.value;
        return out;
    };
    // live:eval.classification packs the model step, the input pixels and the class scores of each row.
    auto reply = [&](const caliper_ui::UiFrameResult& request, std::int64_t step, double confidence,
                    std::uint64_t generation) {
        REQUIRE(request.commands.size() == 1);
        const auto& bytes = *request.commands.front().buffers.at("values");
        const std::size_t rows = bytes.size() / (784 * sizeof(float));
        REQUIRE(rows == positions);
        std::vector<double> values(rows * 795, 0.0);
        for (std::size_t row = 0; row < rows; ++row) {
            const std::size_t offset = row * 795;
            values[offset] = static_cast<double>(step);
            for (std::size_t pixel = 0; pixel < 784; ++pixel) {
                float value;
                std::memcpy(&value, bytes.data() + (row * 784 + pixel) * sizeof(float), sizeof(float));
                values[offset + 1 + pixel] = value;
            }
            values[offset + 785 + 7] = confidence;
            values[offset + 785 + 8] = 1.0 - confidence;
        }
        return caliper_ui::UiTensorData{{static_cast<std::int64_t>(rows), 795}, "f32", std::move(values), false,
                                        generation};
    };

    model_update(12, 41);
    input.tensors["eval_result"] = reply(frame(), 12, 0.75, 1);
    frame();
    REQUIRE(input.states.at("completed") == positions);

    model_update(13, 42);
    auto current = reply(frame(), 13, 0.875, 3);
    REQUIRE(input.states.at("completed") == 0);

    auto& older = input.tensors.at("eval_result");
    REQUIRE(std::equal(older.values.begin() + 1, older.values.begin() + 785, current.values.begin() + 1));
    // A later publication can carry the same cover input from the previous step.
    older.generation = 2;
    frame();
    CHECK(input.states.at("completed") == 0);
    CHECK(input.states.at("retained") == true);

    input.tensors["eval_result"] = std::move(current);
    frame();
    CHECK(input.states.at("completed") == positions);
    CHECK(input.states.at("score_step") == 13);
    CHECK(input.states.at("score_7").get<double>() == doctest::Approx(0.875));
}

TEST_CASE("ui_piece: the occlusion probe retains labels and rejects stale replies") {
    const auto path = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT)
        / "examples/mnist/pieces/mnist_transform_probe/10/ui.luau";
    const std::string source = read_text_file(path);
    REQUIRE_FALSE(source.empty());
    const auto checked = caliper_ui::check_and_compile_ui_piece(source);
    REQUIRE_MESSAGE(checked.ok(), checked.diagnostic.message);
    // The shift scan has its own cases in test_probe_scan.cpp.
    for (const bool shift : {false}) {
        CAPTURE(shift);
        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(source), vm.diagnostic().message);
        HeadlessVectorBackend backend;
        caliper_ui::UiFrameInput input;
        input.width = 640;
        input.height = 600;
        input.step = 12;
        input.states = {{"probe_method", shift ? "shift" : "occlusion"}, {"probe_digit", 0},
                        {"probe_x", shift ? 0 : 11}, {"probe_y", shift ? 0 : 11}, {"cover_index", 3}};
        std::vector<double> images(2 * 784, 0.0);
        // Distinct off-center impulses let the test identify integer translations without interpolation.
        images[9 * 28 + 8] = 1;
        images[784 + 18 * 28 + 17] = 0.75;
        for (int page = 0; page < 8; ++page)
            input.tensors["images_" + std::to_string(page)] =
                {{64, 784}, "f32", std::vector<double>(64 * 784, 0.0)};
        std::copy(images.begin(), images.end(), input.tensors["images_0"].values.begin());
        input.tensors["labels"] = {{2}, "f32", {7, 4}};
        auto frame = [&]() {
            ++input.frame;
            const auto out = vm.frame(input, backend);
            REQUIRE_MESSAGE(out.ok(), out.error.message);
            for (const auto& write : out.state_writes) input.states[write.id] = write.value;
            return out;
        };
        auto submit = frame();
        REQUIRE(submit.commands.size() == 1);
        REQUIRE(submit.commands[0].name == "run.eval");
        const auto& bytes = *submit.commands[0].buffers.at("values");
        const std::size_t n = bytes.size() / (784 * sizeof(float));
        REQUIRE(n == (shift ? 18 : 32));
        std::vector<double> normalized(n * 784);
        for (std::size_t i = 0; i < normalized.size(); ++i) {
            float value;
            std::memcpy(&value, bytes.data() + i * sizeof(float), sizeof(float));
            normalized[i] = value;
        }
        if (!shift) {
            CHECK(normalized[11 * 28 + 11] == 0.0);
            CHECK(normalized[16 * 28 + 16] == 0.0);
            CHECK(normalized[17 * 28 + 17] == doctest::Approx(-0.1307 / 0.3081));
        }
        std::vector<double> probabilities(n * 10, 0.0);
        for (std::size_t row = 0; row < n; ++row) {
            int brightest = 0;
            for (int i = 1; i < 784; ++i)
                if (normalized[row * 784 + i] > normalized[row * 784 + brightest]) brightest = i;
            const bool second_digit = brightest / 28 >= 17;
            const bool down_shift = brightest / 28 == 10 && brightest % 28 == 8;
            const int top = second_digit || down_shift ? 4 : 3;
            probabilities[row * 10 + top] = 0.8;
            probabilities[row * 10 + 7] = 0.2;
        }
        std::vector<double> paired(n * 795);
        for (std::size_t row = 0; row < n; ++row) {
            paired[row * 795] = 12;
            std::copy_n(normalized.begin() + row * 784, 784, paired.begin() + row * 795 + 1);
            std::copy_n(probabilities.begin() + row * 10, 10, paired.begin() + row * 795 + 785);
        }
        input.tensors["eval_result"] = {{static_cast<int64_t>(n), 795}, "f32", paired, false, 0};
        frame();
        CHECK(input.states["completed"] == 0); // Old versions cannot satisfy a new request.
        input.tensors["eval_result"].generation = 1;
        input.tensors["eval_result"].values[784] += 1;
        frame();
        CHECK(input.states["completed"] == 0); // Another control's input cannot become this probe's result.
        input.tensors["eval_result"].values = paired;
        frame();
        CHECK(input.states["completed"] == n);
        CHECK(input.states["true_class"] == 7); // The baseline prediction is deliberately wrong.
        CHECK(input.states["score_7"].get<double>() == doctest::Approx(0.2));
        if (shift) {
            CHECK(input.states["complete_digits"] == 2);
            CHECK(input.states["top1_change"].get<double>() == doctest::Approx(0.5));
            CHECK(input.states["consistency"].get<double>() == doctest::Approx(73.0 / 81.0));
        }
        input.states["probe_x"] = shift ? 1 : 0;
        frame();
        if (!shift) CHECK(input.states["retained"] == true);
    }
}

TEST_CASE("ui_piece: Digit Occlusion has no 28 px cover, resizes a live rectangular cover, preserves the complete map during a scan, and matches direct evaluation") {
    const auto probe_path = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT)
        / "examples/mnist/pieces/mnist_transform_probe/10/ui.luau";
    const auto scores_path = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT)
        / "examples/mnist/pieces/occlusion_probe_scores/2/ui.luau";
    const std::string probe_source = read_text_file(probe_path);
    const std::string scores_source = read_text_file(scores_path);

    const auto checked_probe = caliper_ui::check_and_compile_ui_piece(probe_source);
    REQUIRE_MESSAGE(checked_probe.ok(), checked_probe.diagnostic.message);
    CHECK(checked_probe.lint.empty());
    const auto checked_scores = caliper_ui::check_and_compile_ui_piece(scores_source);
    REQUIRE_MESSAGE(checked_scores.ok(), checked_scores.diagnostic.message);
    CHECK(checked_scores.lint.empty());

    caliper_ui::UiVm vm;
    REQUIRE_MESSAGE(vm.load(probe_source), vm.diagnostic().message);

    struct AdjustableOcclusionBackend final : RecordingBackend {
        caliper_ui::VectorSurface surface;
        caliper_ui::UiCanvasInput next_input{};
        float last_canvas_w = 640.0f;
        float last_canvas_h = 520.0f;
        float digit_top = 0.0f;
        float digit_size = 0.0f;
        std::vector<std::string> labels;
        std::vector<std::string> cover_items;
        int last_cover_seg = 0;
        int override_cover_seg = 0;
        std::vector<std::uint32_t> colors;
        int map_w = 0;
        int map_h = 0;

        std::pair<float, float> avail_size() override { return {640.0f, 520.0f}; }

        caliper_ui::VectorPointerScreen make_ptr() const {
            caliper_ui::VectorPointerScreen p;
            p.hovered = next_input.hovered;
            p.active = next_input.active;
            p.screen_pos = ImVec2(next_input.x, next_input.y);
            p.screen_delta = ImVec2(next_input.dx, next_input.dy);
            p.screen_press_origin = ImVec2(next_input.origin_x, next_input.origin_y);
            p.down = next_input.down.left;
            p.pressed = next_input.pressed.left;
            p.released = next_input.released.left;
            p.clicked = next_input.clicked.left;
            p.double_clicked = next_input.double_clicked.left;
            p.hit_enabled = next_input.hovered || next_input.active;
            return p;
        }

        caliper_ui::UiCanvasInput canvas_begin(std::string_view, float w, float h) override {
            last_canvas_w = std::max(1.0f, w);
            last_canvas_h = std::max(1.0f, h);
            surface.begin(nullptr, ImVec2(0.0f, 0.0f), ImVec2(last_canvas_w, last_canvas_h),
                          ImVec2(0.0f, 0.0f), make_ptr());
            return next_input;
        }
        std::string canvas_finish() override { return surface.finish(); }
        void canvas_unwind() override { surface.unwind(); }
        std::string canvas_hit() const override { return surface.live_hit_id(); }
        caliper_ui::UiCanvasInput canvas_input() const override { return next_input; }
        bool canvas_push_transform(std::string*) override { return surface.push_transform(); }
        bool canvas_pop_transform(std::string*) override { return surface.pop_transform(); }
        void canvas_reset_transform() override { surface.reset_transform(); }
        bool canvas_translate(float dx, float dy, std::string*) override {
            surface.translate(dx, dy);
            return true;
        }
        bool canvas_scale(float sx, float sy, std::string*) override {
            surface.scale(sx, sy);
            return true;
        }
        std::pair<float, float> canvas_to_local(float sx, float sy) const override {
            const ImVec2 p = surface.to_local(sx, sy);
            return {p.x, p.y};
        }
        std::pair<float, float> canvas_to_screen(float lx, float ly) const override {
            const ImVec2 p = surface.to_screen(lx, ly);
            return {p.x, p.y};
        }
        caliper_ui::UiGesturePointer gesture_pointer() const override {
            caliper_ui::UiGesturePointer ptr;
            ptr.valid = true;
            ptr.hovered = next_input.hovered;
            ptr.surface_active = next_input.active;
            ptr.local_x = next_input.x;
            ptr.local_y = next_input.y;
            ptr.screen_x = next_input.x;
            ptr.screen_y = next_input.y;
            ptr.surface_w = last_canvas_w;
            ptr.surface_h = last_canvas_h;
            ptr.left_down = next_input.down.left;
            ptr.left_pressed = next_input.pressed.left;
            ptr.left_released = next_input.released.left;
            return ptr;
        }

        std::pair<int, bool> segmented(std::string_view label, int current,
                                       const std::vector<std::string>& items) override {
            if (label == "Cover") {
                cover_items = items;
                last_cover_seg = current;
                if (override_cover_seg > 0) {
                    const int pick = override_cover_seg;
                    override_cover_seg = 0;
                    return {pick, pick != current};
                }
            }
            return {current, false};
        }

        void canvas_text(float, float, std::string_view text, std::uint32_t, bool) override {
            labels.emplace_back(text);
        }

        void canvas_image(float, float y, float disp_w, float, int w, int h,
                          const std::uint32_t* rgba, bool) override {
            if (w == 28 && h == 28) {
                digit_top = y;
                digit_size = disp_w;
            } else {
                map_w = w;
                map_h = h;
                colors.assign(rgba, rgba + static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
            }
        }
    } backend;

    // Non-uniform 28x28 digit so every (x, y) occlusion yields a distinct occluded input.
    std::vector<double> digit_pixels(784, 0.0);
    for (int row = 0; row < 28; ++row) {
        for (int col = 0; col < 28; ++col) {
            digit_pixels[static_cast<std::size_t>(row * 28 + col)] =
                static_cast<double>((row * 29 + col * 17 + 13) % 251) / 255.0;
        }
    }
    auto direct_eval = [](const float* norm784) {
        std::array<double, 10> logits{};
        double max_logit = -std::numeric_limits<double>::infinity();
        for (int c = 0; c < 10; ++c) {
            double acc = 0.0;
            for (int i = 0; i < 784; ++i) {
                acc += static_cast<double>(norm784[i]) *
                       std::cos(static_cast<double>((i + 1) * (c + 1)) * 0.037);
            }
            logits[static_cast<std::size_t>(c)] = acc / 64.0;
            max_logit = std::max(max_logit, logits[static_cast<std::size_t>(c)]);
        }
        std::array<double, 10> probs{};
        double sum = 0.0;
        for (int c = 0; c < 10; ++c) {
            probs[static_cast<std::size_t>(c)] = std::exp(logits[static_cast<std::size_t>(c)] - max_logit);
            sum += probs[static_cast<std::size_t>(c)];
        }
        for (double& p : probs) p /= sum;
        return probs;
    };
    auto direct_occlusion = [&](int cw, int ch, int x, int y) {
        std::array<float, 784> norm{};
        for (int row = 0; row < 28; ++row) {
            for (int col = 0; col < 28; ++col) {
                double v = digit_pixels[static_cast<std::size_t>(row * 28 + col)];
                if (col >= x && col < x + cw && row >= y && row < y + ch) v = 0.1307;
                norm[static_cast<std::size_t>(row * 28 + col)] = static_cast<float>((v - 0.1307) / 0.3081);
            }
        }
        return direct_eval(norm.data());
    };

    caliper_ui::UiFrameInput input;
    input.width = 640;
    input.height = 600;
    input.step = 12;
    input.cursor.step = input.cursor.latest = 12;
    input.states = {{"cover_index", 3}, {"cover_width", 6}, {"cover_height", 6}, {"probe_x", 11}, {"probe_y", 11}};
    for (int page = 0; page < 8; ++page) {
        std::vector<double> page_vals(64 * 784, 0.0);
        if (page == 0) std::copy(digit_pixels.begin(), digit_pixels.end(), page_vals.begin());
        input.tensors["images_" + std::to_string(page)] = {{64, 784}, "f32", std::move(page_vals)};
    }
    input.tensors["labels"] = {{1}, "f32", {7}};

    auto frame = [&]() {
        backend.labels.clear();
        backend.colors.clear();
        backend.map_w = 0;
        backend.map_h = 0;
        ++input.frame;
        auto out = vm.frame(input, backend);
        REQUIRE_MESSAGE(out.ok(), out.error.message);
        for (const auto& write : out.state_writes) input.states[write.id] = write.value;
        return out;
    };
    auto displays = [&](std::string_view label) {
        return std::any_of(backend.labels.begin(), backend.labels.end(),
                           [&](const auto& entry) { return entry == label; });
    };
    std::uint64_t generation = 0;
    auto answer_eval = [&](const caliper_ui::UiCommandCall& cmd) {
        REQUIRE(cmd.name == "run.eval");
        const auto& bytes = *cmd.buffers.at("values");
        const std::size_t rows = bytes.size() / (784 * sizeof(float));
        REQUIRE(rows > 0);
        std::vector<double> values(rows * 795, 0.0);
        std::array<float, 784> row_in{};
        for (std::size_t r = 0; r < rows; ++r) {
            const std::size_t off = r * 795;
            values[off] = 12.0;
            std::memcpy(row_in.data(), bytes.data() + r * 784 * sizeof(float), 784 * sizeof(float));
            for (std::size_t i = 0; i < 784; ++i) values[off + 1 + i] = static_cast<double>(row_in[i]);
            const auto probs = direct_eval(row_in.data());
            for (int c = 0; c < 10; ++c) values[off + 785 + static_cast<std::size_t>(c)] = probs[static_cast<std::size_t>(c)];
        }
        input.tensors["eval_result"] = {{static_cast<std::int64_t>(rows), 795}, "f32", std::move(values), false,
                                        ++generation};
        return static_cast<int>(rows);
    };

    // 1. Verify the 28 px cover is removed and complete the initial 6x6 (23x23 = 529) scan.
    auto req = frame();
    CHECK(backend.cover_items == std::vector<std::string>{"3 px: conv1", "5 px: conv2", "6 px: pool", "Free"});
    CHECK(std::find(backend.cover_items.begin(), backend.cover_items.end(), "28 px: dense") == backend.cover_items.end());
    CHECK(backend.last_cover_seg == 3);
    CHECK(backend.colors.empty());

    constexpr int initial_total = 23 * 23;
    for (int sent = 0; sent < initial_total;) {
        REQUIRE(req.commands.size() == 1);
        sent += answer_eval(req.commands[0]);
        req = frame();
        if (sent < initial_total) CHECK(backend.colors.empty());
    }
    CHECK(input.states.at("completed") == initial_total);
    REQUIRE(backend.map_w == 23);
    REQUIRE(backend.map_h == 23);
    REQUIRE(backend.colors.size() == initial_total);
    const auto initial_colors = backend.colors;
    const auto initial_labels = backend.labels;
    REQUIRE(backend.digit_size > 0.0f);

    // 2. Resize the cover from 6x6 to a 7x4 rectangle by dragging the bottom-right corner handle.
    const float cell = backend.digit_size / 28.0f;
    const float start_x = 17.0f * cell;
    const float start_y = backend.digit_top + 17.0f * cell;
    const float end_x = 18.0f * cell;
    const float end_y = backend.digit_top + 15.0f * cell;

    backend.next_input = {};
    backend.next_input.hovered = true;
    backend.next_input.active = true;
    backend.next_input.x = start_x;
    backend.next_input.y = start_y;
    backend.next_input.down.left = true;
    backend.next_input.pressed.left = true;
    frame();

    backend.next_input.x = end_x;
    backend.next_input.y = end_y;
    backend.next_input.pressed.left = false;
    backend.next_input.dragging = true;
    auto rect_req = frame();
    CHECK(input.states.at("cover_width") == 7);
    CHECK(input.states.at("cover_height") == 4);
    CHECK(input.states.at("cover_index") == 0);
    CHECK(input.states.at("completed") == 0);
    CHECK(backend.map_w == 23);
    CHECK(backend.map_h == 23);
    CHECK(backend.colors == initial_colors);
    CHECK(displays("0/550"));
    REQUIRE(rect_req.commands.size() == 1);

    backend.next_input.down.left = false;
    backend.next_input.dragging = false;
    backend.next_input.released.left = true;
    backend.next_input.active = false;
    auto release_out = frame();
    CHECK(release_out.commands.empty());
    CHECK(backend.last_cover_seg == 4);
    CHECK(backend.colors == initial_colors);
    backend.next_input = {};

    // 3. Drive all 22x25 = 550 positions of the 7x4 rectangular scan.
    constexpr int rect_w = 22;
    constexpr int rect_h = 25;
    constexpr int rect_total = rect_w * rect_h;
    const auto expected_cursor = direct_occlusion(7, 4, 11, 11);
    const int expected_cursor_case = 11 * rect_w + 11 + 1;

    caliper_ui::UiCommandCall pending_cmd = rect_req.commands[0];
    int rect_sent = 0;
    int batch_num = 0;
    while (rect_sent < rect_total) {
        ++batch_num;
        rect_sent += answer_eval(pending_cmd);
        auto out = frame();
        if (batch_num == 1) {
            // Single-position cursor probe updates immediately on batch 1.
            CHECK(input.states.at("retained") == false);
            CHECK(input.states.at("score_case") == expected_cursor_case);
            for (int c = 0; c < 10; ++c) {
                CHECK(input.states.at("score_" + std::to_string(c)).get<double>() ==
                      doctest::Approx(expected_cursor[static_cast<std::size_t>(c)]).epsilon(1e-6));
            }
        }
        if (rect_sent < rect_total) {
            // Previous complete 23x23 map remains on screen with zero blanking and no partial map.
            CHECK(backend.map_w == 23);
            CHECK(backend.map_h == 23);
            CHECK(backend.colors == initial_colors);
            CHECK(displays(std::to_string(rect_sent) + "/550"));
            // Range labels of the previous complete scan stay intact while the new scan computes.
            for (const auto& lbl : initial_labels) {
                if (lbl.rfind("0.", 0) == 0) CHECK(displays(lbl));
            }
            REQUIRE(out.commands.size() == 1);
            pending_cmd = out.commands[0];
        } else {
            // Final batch swaps the full 22x25 map in one frame and clears the progress indicator.
            CHECK(input.states.at("completed") == rect_total);
            CHECK(backend.map_w == rect_w);
            CHECK(backend.map_h == rect_h);
            REQUIRE(backend.colors.size() == rect_total);
            CHECK_FALSE(displays("550/550"));
            CHECK(out.commands.empty());
        }
    }

    // 4. Verify the full 22x25 rectangular map against direct evaluation at every position.
    std::vector<double> expected_true_p(rect_total, 0.0);
    double low = std::numeric_limits<double>::infinity();
    double high = -std::numeric_limits<double>::infinity();
    for (int y = 0; y < rect_h; ++y) {
        for (int x = 0; x < rect_w; ++x) {
            const auto probs = direct_occlusion(7, 4, x, y);
            const double p = probs[7];
            expected_true_p[static_cast<std::size_t>(y * rect_w + x)] = p;
            low = std::min(low, p);
            high = std::max(high, p);
        }
    }
    REQUIRE(high > low);
    for (int idx = 0; idx < rect_total; ++idx) {
        const double norm = (expected_true_p[static_cast<std::size_t>(idx)] - low) / (high - low);
        std::uint32_t expected_color = 0;
        REQUIRE(caliper_ui::evaluate_ui_colormap("viridis", norm, &expected_color));
        CHECK(backend.colors[static_cast<std::size_t>(idx)] == expected_color);
    }
    // Also verify published scores match direct evaluation for sampled cells across the rectangular grid.
    for (const auto [sx, sy] : {std::pair{0, 0}, std::pair{rect_w - 1, 0}, std::pair{0, rect_h - 1},
                                std::pair{rect_w - 1, rect_h - 1}, std::pair{13, 7}}) {
        input.states["probe_x"] = sx;
        input.states["probe_y"] = sy;
        CHECK(frame().commands.empty());
        const auto probs = direct_occlusion(7, 4, sx, sy);
        CHECK(input.states.at("retained") == false);
        CHECK(input.states.at("score_case") == sy * rect_w + sx + 1);
        for (int c = 0; c < 10; ++c) {
            CHECK(input.states.at("score_" + std::to_string(c)).get<double>() ==
                  doctest::Approx(probs[static_cast<std::size_t>(c)]).epsilon(1e-6));
        }
    }

    // 5. Verify 28x28 is clamped to 27x27, presets snap cleanly, and scores v3 shows W x H.
    input.states["cover_width"] = 28;
    input.states["cover_height"] = 28;
    frame();
    CHECK(input.states.at("cover_width") == 27);
    CHECK(input.states.at("cover_height") == 27);
    CHECK(input.states.at("cover_index") == 0);

    backend.override_cover_seg = 1;
    frame();
    CHECK(input.states.at("cover_width") == 3);
    CHECK(input.states.at("cover_height") == 3);
    CHECK(input.states.at("cover_index") == 1);

    input.states["cover_index"] = 2;
    frame();
    CHECK(input.states.at("cover_width") == 5);
    CHECK(input.states.at("cover_height") == 5);
    CHECK(input.states.at("cover_index") == 2);

    // Dragging the corner handle past the right edge of the 28x28 digit keeps the press-time anchor without multi-frame drift.
    input.states["probe_x"] = 11;
    input.states["probe_y"] = 11;
    frame();
    backend.next_input = {};
    backend.next_input.hovered = true;
    backend.next_input.active = true;
    backend.next_input.x = 16.0f * cell;
    backend.next_input.y = backend.digit_top + 16.0f * cell;
    backend.next_input.down.left = true;
    backend.next_input.pressed.left = true;
    frame();
    for (int hold = 0; hold < 4; ++hold) {
        backend.next_input.x = 30.0f * cell;
        backend.next_input.y = backend.digit_top + 18.0f * cell;
        backend.next_input.pressed.left = false;
        backend.next_input.dragging = true;
        frame();
        CHECK(input.states.at("probe_x") == 9);
        CHECK(input.states.at("probe_y") == 11);
        CHECK(input.states.at("cover_width") == 19);
        CHECK(input.states.at("cover_height") == 7);
    }
    backend.next_input.down.left = false;
    backend.next_input.dragging = false;
    backend.next_input.released.left = true;
    backend.next_input.active = false;
    frame();
    backend.next_input = {};

    // A tall 1x27 cover at the right edge (x = 27, y = 0) never captures pointer drags over response_map.
    input.states["cover_width"] = 1;
    input.states["cover_height"] = 27;
    input.states["probe_x"] = 27;
    input.states["probe_y"] = 0;
    frame();
    REQUIRE(input.states.at("probe_x") == 27);
    REQUIRE(input.states.at("probe_y") == 0);
    const float map_press_x = backend.digit_size + 24.0f;
    const float map_press_y = backend.digit_top + 13.5f * cell;
    backend.next_input.hovered = true;
    backend.next_input.active = true;
    backend.next_input.x = map_press_x;
    backend.next_input.y = map_press_y;
    backend.next_input.down.left = true;
    backend.next_input.pressed.left = true;
    frame();
    backend.next_input.x = map_press_x - 6.0f * cell;
    backend.next_input.y = map_press_y + 2.0f * cell;
    backend.next_input.pressed.left = false;
    backend.next_input.dragging = true;
    frame();
    CHECK(input.states.at("probe_x") == 27);
    CHECK(input.states.at("probe_y") == 0);
    backend.next_input = {};

    caliper_ui::UiVm scores_vm;
    REQUIRE_MESSAGE(scores_vm.load(scores_source), scores_vm.diagnostic().message);
    RecordingBackend scores_backend;
    caliper_ui::UiFrameInput scores_in;
    scores_in.width = 320;
    scores_in.height = 600;
    scores_in.states = {{"probe_method", "occlusion"}, {"probe_digit", 0}, {"true_class", 7},
                        {"probe_x", 11}, {"probe_y", 11}, {"cover_width", 7}, {"cover_height", 4}};
    REQUIRE_MESSAGE(scores_vm.frame(scores_in, scores_backend).ok(), "occlusion_probe_scores frame failed");
    auto scores_has = [&](std::string_view needle) {
        return std::any_of(scores_backend.calls.begin(), scores_backend.calls.end(),
                           [&](const RecordedCall& c) { return c.kind == "text" && c.label == needle; });
    };
    CHECK(scores_has("Cover 7 x 4 px  /  Origin (+11, +11)"));
    CHECK(scores_has("Window: 3, 5, 6 px or free W x H."));
}

TEST_CASE("ui_piece: Digit Occlusion draws categorical predicted-class map without color bar and lists present classes") {
    const auto probe_path = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT)
        / "examples/mnist/pieces/mnist_transform_probe/10/ui.luau";
    const std::string probe_source = read_text_file(probe_path);

    const auto checked_probe = caliper_ui::check_and_compile_ui_piece(probe_source);
    REQUIRE_MESSAGE(checked_probe.ok(), checked_probe.diagnostic.message);
    CHECK(checked_probe.lint.empty());

    caliper_ui::UiVm vm;
    REQUIRE_MESSAGE(vm.load(probe_source), vm.diagnostic().message);

    struct RectDraw {
        float x = 0.0f;
        float y = 0.0f;
        float w = 0.0f;
        float h = 0.0f;
        std::uint32_t color = 0;
    };
    struct LineDraw {
        float x1 = 0.0f;
        float y1 = 0.0f;
        float x2 = 0.0f;
        float y2 = 0.0f;
        std::uint32_t color = 0;
    };
    struct TextDraw {
        float x = 0.0f;
        float y = 0.0f;
        std::string text;
        std::uint32_t color = 0;
        caliper_ui::UiCanvasTextOptions opts{};
    };
    struct ImageDraw {
        float x = 0.0f;
        float y = 0.0f;
        float disp_w = 0.0f;
        float disp_h = 0.0f;
        int w = 0;
        int h = 0;
    };

    struct CategoricalBackend final : RecordingBackend {
        caliper_ui::VectorSurface surface;
        caliper_ui::UiCanvasInput next_input{};
        float avail_w = 640.0f;
        float avail_h = 520.0f;
        float last_canvas_w = 640.0f;
        float last_canvas_h = 520.0f;
        int override_map_seg = 0;
        std::vector<std::string> combo_labels;
        std::vector<std::string> tooltips;
        std::vector<RectDraw> filled_rects;
        std::vector<RectDraw> stroke_rects;
        std::vector<LineDraw> lines;
        std::vector<TextDraw> texts;
        std::vector<ImageDraw> images;

        void clear_frame() {
            combo_labels.clear();
            tooltips.clear();
            filled_rects.clear();
            stroke_rects.clear();
            lines.clear();
            texts.clear();
            images.clear();
        }

        std::pair<float, float> avail_size() override { return {avail_w, avail_h}; }

        caliper_ui::VectorPointerScreen make_ptr() const {
            caliper_ui::VectorPointerScreen p;
            p.hovered = next_input.hovered;
            p.active = next_input.active;
            p.screen_pos = ImVec2(next_input.x, next_input.y);
            p.screen_delta = ImVec2(next_input.dx, next_input.dy);
            p.screen_press_origin = ImVec2(next_input.origin_x, next_input.origin_y);
            p.down = next_input.down.left;
            p.pressed = next_input.pressed.left;
            p.released = next_input.released.left;
            p.clicked = next_input.clicked.left;
            p.double_clicked = next_input.double_clicked.left;
            p.hit_enabled = next_input.hovered || next_input.active;
            return p;
        }

        caliper_ui::UiCanvasInput canvas_begin(std::string_view, float w, float h) override {
            last_canvas_w = std::max(1.0f, w);
            last_canvas_h = std::max(1.0f, h);
            surface.begin(nullptr, ImVec2(0.0f, 0.0f), ImVec2(last_canvas_w, last_canvas_h),
                          ImVec2(0.0f, 0.0f), make_ptr());
            return next_input;
        }
        std::string canvas_finish() override { return surface.finish(); }
        void canvas_unwind() override { surface.unwind(); }
        std::string canvas_hit() const override { return surface.live_hit_id(); }
        caliper_ui::UiCanvasInput canvas_input() const override { return next_input; }
        bool canvas_push_transform(std::string*) override { return surface.push_transform(); }
        bool canvas_pop_transform(std::string*) override { return surface.pop_transform(); }
        void canvas_reset_transform() override { surface.reset_transform(); }
        bool canvas_translate(float dx, float dy, std::string*) override {
            surface.translate(dx, dy);
            return true;
        }
        bool canvas_scale(float sx, float sy, std::string*) override {
            surface.scale(sx, sy);
            return true;
        }
        std::pair<float, float> canvas_to_local(float sx, float sy) const override {
            const ImVec2 p = surface.to_local(sx, sy);
            return {p.x, p.y};
        }
        std::pair<float, float> canvas_to_screen(float lx, float ly) const override {
            const ImVec2 p = surface.to_screen(lx, ly);
            return {p.x, p.y};
        }
        caliper_ui::UiGesturePointer gesture_pointer() const override {
            caliper_ui::UiGesturePointer ptr;
            ptr.valid = true;
            ptr.hovered = next_input.hovered;
            ptr.surface_active = next_input.active;
            ptr.local_x = next_input.x;
            ptr.local_y = next_input.y;
            ptr.screen_x = next_input.x;
            ptr.screen_y = next_input.y;
            ptr.surface_w = last_canvas_w;
            ptr.surface_h = last_canvas_h;
            ptr.left_down = next_input.down.left;
            ptr.left_pressed = next_input.pressed.left;
            ptr.left_released = next_input.released.left;
            return ptr;
        }

        std::pair<int, bool> segmented(std::string_view label, int current,
                                       const std::vector<std::string>&) override {
            if (label == "Map" && override_map_seg > 0) {
                const int pick = override_map_seg;
                override_map_seg = 0;
                return {pick, pick != current};
            }
            return {current, false};
        }

        std::pair<int, bool> combo(std::string_view label, int current,
                                   const std::vector<std::string>& items) override {
            combo_labels.emplace_back(label);
            if (items.empty()) return {1, false};
            return {std::max(1, std::min(static_cast<int>(items.size()), current)), false};
        }

        void tooltip(std::string_view text) override { tooltips.emplace_back(text); }

        void canvas_rect_filled(float x, float y, float w, float h, std::uint32_t color) override {
            filled_rects.push_back({x, y, w, h, color});
        }
        void canvas_rect(float x, float y, float w, float h, std::uint32_t color, float) override {
            stroke_rects.push_back({x, y, w, h, color});
        }
        void canvas_line(float x1, float y1, float x2, float y2, std::uint32_t color, float) override {
            lines.push_back({x1, y1, x2, y2, color});
        }
        void canvas_text(float x, float y, std::string_view text, std::uint32_t color, bool mono) override {
            caliper_ui::UiCanvasTextOptions o{};
            o.mono = mono;
            texts.push_back({x, y, std::string(text), color, o});
        }
        bool canvas_text_ex(float x, float y, std::string_view text, std::uint32_t color,
                            const caliper_ui::UiCanvasTextOptions& opts, bool, std::string*) override {
            texts.push_back({x, y, std::string(text), color, opts});
            return true;
        }
        void canvas_image(float x, float y, float disp_w, float disp_h, int w, int h,
                          const std::uint32_t*, bool) override {
            images.push_back({x, y, disp_w, disp_h, w, h});
        }
    } backend;

    auto with_alpha = [](std::uint32_t color, std::uint32_t alpha) -> std::uint32_t {
        return (color & 0x00ffffffu) | ((alpha & 0xffu) << 24);
    };

    // Uniform 0.9 digit so the occluded cover (fill 0.1307 -> normalized 0.0) reveals exact (cx, cy).
    caliper_ui::UiFrameInput input;
    input.width = 640.0f;
    input.height = 520.0f;
    input.step = 12;
    input.cursor.step = input.cursor.latest = 12;
    // 24x24 cover yields a 5x5 = 25-cell grid that finishes in a single 32-row eval batch.
    input.states = {{"cover_index", 0}, {"cover_width", 24}, {"cover_height", 24}, {"probe_x", 0}, {"probe_y", 0}};
    for (int page = 0; page < 8; ++page) {
        std::vector<double> page_vals(64 * 784, 0.9);
        input.tensors["images_" + std::to_string(page)] = {{64, 784}, "f32", std::move(page_vals)};
    }
    input.tensors["labels"] = {{1}, "f32", {7}};

    auto frame = [&]() {
        backend.clear_frame();
        ++input.frame;
        auto out = vm.frame(input, backend);
        REQUIRE_MESSAGE(out.ok(), out.error.message);
        for (const auto& write : out.state_writes) input.states[write.id] = write.value;
        return out;
    };
    auto has_text = [&](std::string_view needle) {
        return std::any_of(backend.texts.begin(), backend.texts.end(),
                           [&](const TextDraw& t) { return t.text == needle; });
    };
    std::uint64_t generation = 0;
    auto answer_eval_with = [&](const caliper_ui::UiCommandCall& cmd, double step_num, auto&& probs_for_cell) {
        REQUIRE(cmd.name == "run.eval");
        const auto& bytes = *cmd.buffers.at("values");
        const std::size_t rows = bytes.size() / (784 * sizeof(float));
        REQUIRE(rows > 0);
        std::vector<double> values(rows * 795, 0.0);
        std::array<float, 784> row_in{};
        for (std::size_t r = 0; r < rows; ++r) {
            const std::size_t off = r * 795;
            values[off] = step_num;
            std::memcpy(row_in.data(), bytes.data() + r * 784 * sizeof(float), 784 * sizeof(float));
            int cx = -1;
            int cy = -1;
            for (int i = 0; i < 784; ++i) {
                values[off + 1 + static_cast<std::size_t>(i)] = static_cast<double>(row_in[static_cast<std::size_t>(i)]);
                if (cx < 0 && std::abs(row_in[static_cast<std::size_t>(i)]) < 1e-4f) {
                    cx = i % 28;
                    cy = i / 28;
                }
            }
            REQUIRE(cx >= 0);
            REQUIRE(cy >= 0);
            const std::array<double, 10> probs = probs_for_cell(cx, cy);
            for (int c = 0; c < 10; ++c) {
                values[off + 785 + static_cast<std::size_t>(c)] = probs[static_cast<std::size_t>(c)];
            }
        }
        input.tensors["eval_result"] = {{static_cast<std::int64_t>(rows), 795}, "f32", std::move(values), false,
                                        ++generation};
    };

    // True class 7 with 4 flips: isolated (1,1)->3, horizontal patch (3,2)&(4,2)->9, adjacent (3,3)->3.
    auto flip_model = [](int cx, int cy) {
        std::array<double, 10> p{};
        p.fill(0.01);
        if ((cx == 1 && cy == 1) || (cx == 3 && cy == 3)) {
            p[3] = 0.72;
            p[7] = 0.20;
        } else if ((cx == 3 && cy == 2) || (cx == 4 && cy == 2)) {
            p[9] = 0.78;
            p[7] = 0.14;
        } else {
            const double true_p = 0.85 - 0.01 * static_cast<double>(cx) - 0.005 * static_cast<double>(cy);
            const double rest = (1.0 - true_p) / 9.0;
            p.fill(rest);
            p[7] = true_p;
        }
        return p;
    };

    // 1. Complete the 5x5 scan in probability mode (map_mode == 1) and verify colorbar + Colormap combo are drawn.
    auto req = frame();
    REQUIRE(req.commands.size() == 1);
    answer_eval_with(req.commands[0], 12.0, flip_model);
    auto done_prob = frame();
    CHECK(done_prob.commands.empty());
    CHECK(input.states.at("completed") == 25);

    const caliper_ui::UiThemeTokens tok = backend.theme_tokens();
    REQUIRE(backend.images.size() == 2u);
    CHECK(backend.images[0].w == 28);
    CHECK(backend.images[0].h == 28);
    CHECK(backend.images[1].w == 5);
    CHECK(backend.images[1].h == 5);
    const float map_top = backend.images[0].y;
    const float map_size = backend.images[0].disp_w;
    const float second_x = map_size + tok.space_3;
    const float scale_y = map_top + map_size + tok.space_2;

    CHECK(std::find(backend.combo_labels.begin(), backend.combo_labels.end(), "Colormap") != backend.combo_labels.end());
    CHECK(has_text("Correct-Class Probability"));
    CHECK(has_text("0.14"));
    CHECK(has_text("0.85"));
    const int prob_scale_strips = static_cast<int>(std::count_if(
        backend.filled_rects.begin(), backend.filled_rects.end(),
        [&](const RectDraw& r) { return r.y >= scale_y - 0.5f && r.x >= second_x - 0.5f; }));
    CHECK(prob_scale_strips == 32);

    // 2. Switch to Top Class (map_mode == 2): no color bar, no Colormap combo, categorical cells + flip outlines + key.
    backend.override_map_seg = 2;
    auto cat_out = frame();
    CHECK(cat_out.commands.empty());
    CHECK(backend.combo_labels.empty());
    CHECK(has_text("Predicted Class"));
    CHECK_FALSE(has_text("Correct-Class Probability"));
    CHECK_FALSE(has_text("0.14"));
    CHECK_FALSE(has_text("0.85"));
    CHECK_FALSE(has_text("2.5"));
    CHECK_FALSE(has_text("5.0"));
    CHECK_FALSE(has_text("7.5"));

    // Only the 28x28 covered digit uses canvas.image; no continuous heatmap image is rendered.
    REQUIRE(backend.images.size() == 1u);
    CHECK(backend.images[0].w == 28);
    CHECK(backend.images[0].h == 28);

    // Compute exact grid geometry (square 5x5 inside (second_x + pad, map_top + pad, size - 2*pad)).
    const float pad = tok.space_2;
    const float inner = std::max(1.0f, map_size - 2.0f * pad);
    const float draw_side = std::max(1.0f, std::floor(inner));
    const float dx = std::floor(second_x + pad + (inner - draw_side) * 0.5f);
    const float dy = std::floor(map_top + pad + (inner - draw_side) * 0.5f);

    // Verify all 25 categorical cells use Class Separation series colors (muted true class, full flipped class).
    const std::uint32_t col_true_muted = with_alpha(caliper_ui::evaluate_ui_series_color(8), 110);
    const std::uint32_t col_flip_3 = caliper_ui::evaluate_ui_series_color(4);
    const std::uint32_t col_flip_9 = caliper_ui::evaluate_ui_series_color(10);
    std::vector<RectDraw> cell_rects;
    for (const RectDraw& r : backend.filled_rects) {
        if (r.x >= dx - 0.5f && r.x + r.w <= dx + draw_side + 0.5f &&
            r.y >= dy - 0.5f && r.y + r.h <= dy + draw_side + 0.5f) {
            cell_rects.push_back(r);
        }
    }
    REQUIRE(cell_rects.size() == 25u);
    for (int row = 0; row < 5; ++row) {
        for (int col = 0; col < 5; ++col) {
            const RectDraw& cell_r = cell_rects[static_cast<std::size_t>(row * 5 + col)];
            std::uint32_t expected_col = col_true_muted;
            if ((col == 1 && row == 1) || (col == 3 && row == 3)) expected_col = col_flip_3;
            else if ((col == 3 && row == 2) || (col == 4 && row == 2)) expected_col = col_flip_9;
            CAPTURE(col);
            CAPTURE(row);
            CHECK(cell_r.color == expected_col);
        }
    }

    // Verify flip outlines: 4 edges around (1,1), 6 outer + 1 separating edge around (3,2)/(4,2) & (3,3) = 13 total.
    CHECK(backend.lines.size() == 13u);
    for (const LineDraw& ln : backend.lines) {
        CHECK(ln.color == tok.text);
        CHECK(ln.y1 <= map_top + map_size + 0.5f);
        CHECK(ln.y2 <= map_top + map_size + 0.5f);
    }
    // No interior vertical seam between same-class flipped neighbors (3,2) and (4,2).
    const float seam_x = std::floor(dx + (4.0f * draw_side) / 5.0f);
    const float row2_y0 = std::floor(dy + (2.0f * draw_side) / 5.0f);
    const float row2_y1 = std::floor(dy + (3.0f * draw_side) / 5.0f);
    const bool has_interior_seam = std::any_of(backend.lines.begin(), backend.lines.end(), [&](const LineDraw& ln) {
        return std::abs(ln.x1 - seam_x) < 0.5f && std::abs(ln.x2 - seam_x) < 0.5f &&
               std::abs(ln.y1 - row2_y0) < 0.5f && std::abs(ln.y2 - row2_y1) < 0.5f;
    });
    CHECK_FALSE(has_interior_seam);

    // Verify scale band has exactly 10 swatches (no colorbar gradient strips) and lists present classes.
    std::vector<RectDraw> swatches;
    for (const RectDraw& r : backend.filled_rects) {
        if (r.y >= scale_y - 0.5f) swatches.push_back(r);
    }
    REQUIRE(swatches.size() == 10u);
    std::sort(swatches.begin(), swatches.end(), [](const RectDraw& a, const RectDraw& b) { return a.x < b.x; });
    const std::set<int> expected_present = {3, 7, 9};
    for (int c = 0; c < 10; ++c) {
        const bool is_present = expected_present.count(c) > 0;
        const std::uint32_t base = caliper_ui::evaluate_ui_series_color(static_cast<std::size_t>(c + 1));
        const std::uint32_t want_fill = is_present ? base : with_alpha(base, 34);
        CAPTURE(c);
        CHECK(swatches[static_cast<std::size_t>(c)].w == doctest::Approx(tok.space_2));
        CHECK(swatches[static_cast<std::size_t>(c)].h == doctest::Approx(tok.space_2));
        CHECK(swatches[static_cast<std::size_t>(c)].color == want_fill);
        const std::string digit_lbl = std::to_string(c);
        const auto it = std::find_if(backend.texts.begin(), backend.texts.end(), [&](const TextDraw& t) {
            return t.y >= scale_y - 0.5f && t.y < scale_y + tok.row_height && t.text == digit_lbl;
        });
        REQUIRE(it != backend.texts.end());
        CHECK(it->color == (is_present ? tok.text : tok.faint));
    }
    CHECK(has_text("Present: 3, 7, 9"));
    CHECK(has_text("Flips: 4"));

    // 3. Hover over flipped cell (1,1) and true-class cell (0,0), then click flipped cell (3,2).
    const float cell11_x = dx + (1.5f * draw_side) / 5.0f;
    const float cell11_y = dy + (1.5f * draw_side) / 5.0f;
    backend.next_input = {};
    backend.next_input.hovered = true;
    backend.next_input.x = cell11_x;
    backend.next_input.y = cell11_y;
    frame();
    REQUIRE(backend.tooltips.size() == 1u);
    CHECK(backend.tooltips[0].find("(+1, +1)") != std::string::npos);
    CHECK(backend.tooltips[0].find("P(7)=0.200") != std::string::npos);
    CHECK(backend.tooltips[0].find("top=3 (flip)") != std::string::npos);

    backend.next_input.x = dx + (0.5f * draw_side) / 5.0f;
    backend.next_input.y = dy + (0.5f * draw_side) / 5.0f;
    frame();
    REQUIRE(backend.tooltips.size() == 1u);
    CHECK(backend.tooltips[0].find("(+0, +0)") != std::string::npos);
    CHECK(backend.tooltips[0].find("top=7") != std::string::npos);
    CHECK(backend.tooltips[0].find("(flip)") == std::string::npos);

    backend.next_input.x = dx + (3.5f * draw_side) / 5.0f;
    backend.next_input.y = dy + (2.5f * draw_side) / 5.0f;
    backend.next_input.clicked.left = true;
    frame();
    CHECK(input.states.at("probe_x") == 3);
    CHECK(input.states.at("probe_y") == 2);
    backend.next_input = {};

    // 4. Re-scan with uniform class 7 predictions and verify the key updates to Present: 7 and Flips: 0.
    input.step = 13;
    input.cursor.step = input.cursor.latest = 13;
    auto uniform_req = frame();
    REQUIRE(uniform_req.commands.size() == 1);
    answer_eval_with(uniform_req.commands[0], 13.0, [](int, int) {
        std::array<double, 10> p{};
        p.fill(0.1 / 9.0);
        p[7] = 0.9;
        return p;
    });
    auto uniform_done = frame();
    CHECK(uniform_done.commands.empty());
    CHECK(has_text("Present: 7"));
    CHECK(has_text("Flips: 0"));
    CHECK(backend.lines.empty());

    // 4b. Verify ten-swatch key bounds, swatch-vs-label separation, and Present/Flips visibility
    //     with all 10 classes present across narrow and wide panels (including min = [42, 25] -> 336x450).
    auto all_ten_eval = [](int cx, int cy) {
        std::array<double, 10> p{};
        p.fill(0.01);
        const int cls = (cy * 5 + cx) % 10;
        p[static_cast<std::size_t>(cls)] = 0.91;
        return p;
    };
    input.step = 14;
    input.cursor.step = input.cursor.latest = 14;
    auto ten_req = frame();
    REQUIRE(ten_req.commands.size() == 1u);
    answer_eval_with(ten_req.commands[0], 14.0, all_ten_eval);
    const std::pair<float, float> key_panels[] = {
        {336.0f, 450.0f},
        {636.0f, 490.0f},
        {636.0f, 560.0f},
        {960.0f, 860.0f},
    };
    for (const auto& [pw, ph] : key_panels) {
        CAPTURE(pw);
        CAPTURE(ph);
        const float controls_px = tok.row_height * 4.0f + tok.space_2 * 3.0f + tok.space_1;
        const float method_px = tok.row_height * 3.0f + tok.space_2;
        const float geom_h = std::max(1.0f, ph - controls_px - method_px);
        backend.avail_w = pw;
        backend.avail_h = geom_h;
        input.width = pw;
        input.height = ph;
        auto ten_out = frame();
        CHECK(ten_out.commands.empty());

        const float sz = std::max(1.0f, std::min((pw - tok.space_3) * 0.5f,
                                                 geom_h - tok.row_height * 3.0f - tok.space_2));
        const float key_x0 = sz + tok.space_3;
        const float key_x1 = key_x0 + sz;
        const float key_y0 = tok.row_height + sz + tok.space_2;

        std::vector<RectDraw> key_swatches;
        for (const RectDraw& r : backend.filled_rects) {
            if (r.y >= key_y0 - 0.5f) {
                key_swatches.push_back(r);
                CHECK(r.x >= key_x0 - 0.5f);
                CHECK(r.x + r.w <= key_x1 + 0.5f);
                CHECK(r.y + r.h <= geom_h + 0.5f);
            }
        }
        REQUIRE(key_swatches.size() == 10u);

        struct Box {
            float x0, y0, x1, y1;
            std::string label;
        };
        std::vector<Box> key_text_boxes;
        bool saw_present_all_ten = false;
        bool saw_flips_23 = false;
        for (const TextDraw& t : backend.texts) {
            if (t.y < key_y0 - 0.5f && t.x < key_x0 - 0.5f) continue;
            if (t.y < tok.row_height - 0.5f) continue;
            const auto [tw, th] = backend.canvas_text_size(t.text, t.opts);
            const float tx0 = t.x - tw * t.opts.align_x;
            const float ty0 = t.y - th * t.opts.align_y;
            const float tx1 = tx0 + tw;
            const float ty1 = ty0 + th;
            CAPTURE(t.text);
            CHECK(tx0 >= key_x0 - 0.5f);
            CHECK(tx1 <= key_x1 + 0.5f);
            CHECK(ty0 >= key_y0 - 0.5f);
            CHECK(ty1 <= geom_h + 0.5f);
            for (const RectDraw& sw_r : key_swatches) {
                const bool overlaps_swatch = tx0 < sw_r.x + sw_r.w - 0.1f && tx1 > sw_r.x + 0.1f &&
                                             ty0 < sw_r.y + sw_r.h - 0.1f && ty1 > sw_r.y + 0.1f;
                CHECK_FALSE(overlaps_swatch);
            }
            for (const Box& prev : key_text_boxes) {
                const bool overlaps_text = tx0 < prev.x1 - 0.1f && tx1 > prev.x0 + 0.1f &&
                                           ty0 < prev.y1 - 0.1f && ty1 > prev.y0 + 0.1f;
                CAPTURE(prev.label);
                CHECK_FALSE(overlaps_text);
            }
            key_text_boxes.push_back({tx0, ty0, tx1, ty1, t.text});
            if (t.text.rfind("Present:", 0) == 0) {
                bool has_all = true;
                for (char d = '0'; d <= '9'; ++d) {
                    if (t.text.find(d) == std::string::npos) has_all = false;
                }
                if (has_all) saw_present_all_ten = true;
            }
            if (t.text == "Flips: 23") saw_flips_23 = true;
        }
        CHECK(saw_present_all_ten);
        CHECK(saw_flips_23);
    }
    backend.avail_w = 640.0f;
    backend.avail_h = 520.0f;
    input.width = 640.0f;
    input.height = 520.0f;

    // 5. Verify zero clipped_text and zero overlapping_text in UiPanelHost across 336x450 (min = [42, 25]),
    //    960x600 (scales 1.0 and 1.25), and 1440x900 (scales 1.0 and 1.25) for subset and all 10 classes.
    PieceDisplay ui;
    ImGuiErrorCounter errors;
    const caliper_ui::UiLookColors base_look = caliper_ui::sternbild_ui_look();
    struct LayoutCase {
        float win_w;
        float win_h;
        float panel_w;
        float panel_h;
        float text_scale;
        bool all_ten_classes;
    };
    const LayoutCase layout_cases[] = {
        {960.0f, 600.0f, 336.0f, 450.0f, 1.0f, false},
        {960.0f, 600.0f, 336.0f, 450.0f, 1.0f, true},
        {960.0f, 600.0f, 636.0f, 490.0f, 1.0f, false},
        {960.0f, 600.0f, 636.0f, 490.0f, 1.0f, true},
        {960.0f, 600.0f, 636.0f, 490.0f, 1.25f, false},
        {960.0f, 600.0f, 636.0f, 490.0f, 1.25f, true},
        {960.0f, 600.0f, 636.0f, 560.0f, 1.0f, false},
        {960.0f, 600.0f, 636.0f, 560.0f, 1.0f, true},
        {1440.0f, 900.0f, 960.0f, 860.0f, 1.0f, false},
        {1440.0f, 900.0f, 960.0f, 860.0f, 1.0f, true},
        {1440.0f, 900.0f, 960.0f, 860.0f, 1.25f, false},
        {1440.0f, 900.0f, 960.0f, 860.0f, 1.25f, true},
    };
    for (const LayoutCase& lc : layout_cases) {
        CAPTURE(lc.win_w);
        CAPTURE(lc.win_h);
        CAPTURE(lc.panel_w);
        CAPTURE(lc.panel_h);
        CAPTURE(lc.text_scale);
        CAPTURE(lc.all_ten_classes);

        caliper_ui::UiLookColors look = base_look;
        look.ui_size *= lc.text_scale;
        look.small_size *= lc.text_scale;
        look.mono_size *= lc.text_scale;
        look.text_scale = lc.text_scale;

        caliper_ui::UiPanelHost host;
        host.set_piece("occlusion_v7_layout", "sha256:occlusion_v7_layout", probe_source);
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);

        caliper_ui::UiFrameInput hin = input;
        hin.width = lc.panel_w;
        hin.height = lc.panel_h;
        hin.dt = 1.0f / 60.0f;
        hin.step = 20;
        hin.cursor.step = hin.cursor.latest = 20;
        hin.cursor.live = true;
        hin.series["loss"] = {{19.0}, {0.12}};
        hin.tensors["eval_result"] = {{1, 795}, "f32", std::vector<double>(795, 0.0), false, 0};
        hin.frame = 0;

        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(lc.win_w, lc.win_h);
        io.MousePos = ImVec2(-1.0f, -1.0f);
        io.MouseDown[0] = false;

        auto draw_host = [&]() {
            ui.new_frame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(lc.panel_w, lc.panel_h));
            ImGui::Begin("Occlusion V7 Layout", nullptr,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                             ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar);
            ++hin.frame;
            const auto out = host.draw(ImVec2(0.0f, 0.0f), ImVec2(lc.panel_w, lc.panel_h), hin, look);
            ImGui::End();
            ImGui::Render();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            REQUIRE_FALSE(out.error_card);
            REQUIRE_MESSAGE(!out.empty_state, out.source_gate.missing);
            for (const auto& write : out.state_writes) hin.states[write.id] = write.value;
            return out;
        };

        auto first = draw_host();
        REQUIRE(first.commands.size() == 1u);
        auto all_ten_model = [](int cx, int cy) {
            std::array<double, 10> p{};
            p.fill(0.01);
            const int cls = (cy * 5 + cx) % 10;
            p[static_cast<std::size_t>(cls)] = 0.91;
            return p;
        };
        if (lc.all_ten_classes) {
            const auto& bytes = *first.commands[0].buffers.at("values");
            const std::size_t rows = bytes.size() / (784 * sizeof(float));
            std::vector<double> values(rows * 795, 0.0);
            std::array<float, 784> row_in{};
            for (std::size_t r = 0; r < rows; ++r) {
                const std::size_t off = r * 795;
                values[off] = 20.0;
                std::memcpy(row_in.data(), bytes.data() + r * 784 * sizeof(float), 784 * sizeof(float));
                int cx = -1, cy = -1;
                for (int i = 0; i < 784; ++i) {
                    values[off + 1 + static_cast<std::size_t>(i)] = static_cast<double>(row_in[static_cast<std::size_t>(i)]);
                    if (cx < 0 && std::abs(row_in[static_cast<std::size_t>(i)]) < 1e-4f) {
                        cx = i % 28;
                        cy = i / 28;
                    }
                }
                const auto probs = all_ten_model(cx, cy);
                for (int c = 0; c < 10; ++c) values[off + 785 + static_cast<std::size_t>(c)] = probs[static_cast<std::size_t>(c)];
            }
            hin.tensors["eval_result"] = {{static_cast<std::int64_t>(rows), 795}, "f32", std::move(values), false, ++generation};
        } else {
            const auto& bytes = *first.commands[0].buffers.at("values");
            const std::size_t rows = bytes.size() / (784 * sizeof(float));
            std::vector<double> values(rows * 795, 0.0);
            std::array<float, 784> row_in{};
            for (std::size_t r = 0; r < rows; ++r) {
                const std::size_t off = r * 795;
                values[off] = 20.0;
                std::memcpy(row_in.data(), bytes.data() + r * 784 * sizeof(float), 784 * sizeof(float));
                int cx = -1, cy = -1;
                for (int i = 0; i < 784; ++i) {
                    values[off + 1 + static_cast<std::size_t>(i)] = static_cast<double>(row_in[static_cast<std::size_t>(i)]);
                    if (cx < 0 && std::abs(row_in[static_cast<std::size_t>(i)]) < 1e-4f) {
                        cx = i % 28;
                        cy = i / 28;
                    }
                }
                const auto probs = flip_model(cx, cy);
                for (int c = 0; c < 10; ++c) values[off + 785 + static_cast<std::size_t>(c)] = probs[static_cast<std::size_t>(c)];
            }
            hin.tensors["eval_result"] = {{static_cast<std::int64_t>(rows), 795}, "f32", std::move(values), false, ++generation};
        }

        const auto prob_frame = draw_host();
        CHECK(hin.states.at("completed") == 25);
        const bool prob_has_colormap = std::any_of(prob_frame.widgets.begin(), prob_frame.widgets.end(),
                                                   [](const auto& w) { return w.kind == "combo" && w.label == "Colormap"; });
        CHECK(prob_has_colormap);
        CHECK_MESSAGE(prob_frame.clipped_text.empty(),
                      (prob_frame.clipped_text.empty() ? std::string() : prob_frame.clipped_text.front()));
        CHECK_MESSAGE(prob_frame.overlapping_text.empty(),
                      (prob_frame.overlapping_text.empty() ? std::string() : prob_frame.overlapping_text.front()));

        // Click the right half ("Top Class") of the "Map" segmented strip.
        const auto map_seg = std::find_if(prob_frame.widgets.begin(), prob_frame.widgets.end(),
                                          [](const auto& w) { return w.kind == "segmented" && w.label == "Map"; });
        REQUIRE(map_seg != prob_frame.widgets.end());
        io.MousePos = ImVec2(map_seg->rect[0] + map_seg->rect[2] * 0.80f,
                             map_seg->rect[1] + map_seg->rect[3] * 0.50f);
        draw_host();
        io.MouseDown[0] = true;
        draw_host();
        io.MouseDown[0] = false;
        draw_host();
        io.MousePos = ImVec2(-1.0f, -1.0f);
        const auto cat_frame = draw_host();
        const bool has_colormap_combo = std::any_of(cat_frame.widgets.begin(), cat_frame.widgets.end(),
                                                    [](const auto& w) { return w.kind == "combo" && w.label == "Colormap"; });
        CHECK_FALSE(has_colormap_combo);
        CHECK_MESSAGE(cat_frame.clipped_text.empty(),
                      (cat_frame.clipped_text.empty() ? std::string() : cat_frame.clipped_text.front()));
        CHECK_MESSAGE(cat_frame.overlapping_text.empty(),
                      (cat_frame.overlapping_text.empty() ? std::string() : cat_frame.overlapping_text.front()));

        // Trigger an in-flight 529-position rescan (completed < total while shown_map stays visible)
        // and verify zero clip or overlap with the "N/529" counter in both Top Class and True-Class P modes.
        hin.step = 21;
        hin.cursor.step = hin.cursor.latest = 21;
        hin.series["loss"] = {{20.0}, {0.11}};
        hin.states["cover_width"] = 6;
        hin.states["cover_height"] = 6;
        const auto cat_rescan_start = draw_host();
        REQUIRE(cat_rescan_start.commands.size() == 1u);
        {
            // Deliver one 32-row batch so completed == 32 (< 529) for multi-digit progress text ("32/529").
            const auto& bytes = *cat_rescan_start.commands[0].buffers.at("values");
            const std::size_t rows = bytes.size() / (784 * sizeof(float));
            std::vector<double> values(rows * 795, 0.0);
            for (std::size_t r = 0; r < rows; ++r) {
                const std::size_t off = r * 795;
                values[off] = 21.0;
                std::array<float, 784> row_in{};
                std::memcpy(row_in.data(), bytes.data() + r * 784 * sizeof(float), 784 * sizeof(float));
                for (int i = 0; i < 784; ++i) {
                    values[off + 1 + static_cast<std::size_t>(i)] = static_cast<double>(row_in[static_cast<std::size_t>(i)]);
                }
                values[off + 785 + 7] = 0.9;
            }
            hin.tensors["eval_result"] = {{static_cast<std::int64_t>(rows), 795}, "f32", std::move(values), false, ++generation};
        }
        const auto cat_rescan = draw_host();
        CHECK(hin.states.at("completed") == 32);
        CHECK_MESSAGE(cat_rescan.clipped_text.empty(),
                      (cat_rescan.clipped_text.empty() ? std::string() : cat_rescan.clipped_text.front()));
        CHECK_MESSAGE(cat_rescan.overlapping_text.empty(),
                      (cat_rescan.overlapping_text.empty() ? std::string() : cat_rescan.overlapping_text.front()));

        // Switch back to True-Class P while the 32/529 rescan is in flight and check layout there too.
        const auto cat_map_seg = std::find_if(cat_rescan.widgets.begin(), cat_rescan.widgets.end(),
                                              [](const auto& w) { return w.kind == "segmented" && w.label == "Map"; });
        REQUIRE(cat_map_seg != cat_rescan.widgets.end());
        io.MousePos = ImVec2(cat_map_seg->rect[0] + cat_map_seg->rect[2] * 0.20f,
                             cat_map_seg->rect[1] + cat_map_seg->rect[3] * 0.50f);
        draw_host();
        io.MouseDown[0] = true;
        draw_host();
        io.MouseDown[0] = false;
        draw_host();
        io.MousePos = ImVec2(-1.0f, -1.0f);
        const auto prob_rescan = draw_host();
        CHECK(hin.states.at("completed") == 32);
        CHECK_MESSAGE(prob_rescan.clipped_text.empty(),
                      (prob_rescan.clipped_text.empty() ? std::string() : prob_rescan.clipped_text.front()));
        CHECK_MESSAGE(prob_rescan.overlapping_text.empty(),
                      (prob_rescan.overlapping_text.empty() ? std::string() : prob_rescan.overlapping_text.front()));
    }
    CHECK_MESSAGE(errors.count == 0, errors.first_message);
}

TEST_CASE("mnist_transform_probe v9: live training step increments never abort an in-flight scan and swap the complete map in one frame") {
    const auto probe_path = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT)
        / "examples/mnist/pieces/mnist_transform_probe/10/ui.luau";
    const std::string probe_source = read_text_file(probe_path);
    const auto checked_probe = caliper_ui::check_and_compile_ui_piece(probe_source);
    REQUIRE_MESSAGE(checked_probe.ok(), checked_probe.diagnostic.message);
    CHECK(checked_probe.lint.empty());

    caliper_ui::UiVm vm;
    REQUIRE_MESSAGE(vm.load(probe_source), vm.diagnostic().message);

    struct LiveProbeBackend final : RecordingBackend {
        caliper_ui::VectorSurface surface;
        caliper_ui::UiCanvasInput next_input;
        float last_canvas_w = 1.0f;
        float last_canvas_h = 1.0f;
        float digit_top = 0.0f;
        float digit_size = 0.0f;
        std::vector<std::string> texts;
        std::vector<std::uint32_t> rect_colors;
        int map_images = 0;
        std::vector<std::uint32_t> last_digit_rgba;
        std::vector<std::uint32_t> last_map_rgba;
        int map_w = 0;
        int map_h = 0;

        void clear_frame() {
            calls.clear();
            texts.clear();
            rect_colors.clear();
            map_images = 0;
        }
        std::pair<float, float> avail_size() override { return {640.0f, 520.0f}; }
        bool area_begin(std::string_view, float, float, float, float, const caliper_ui::UiAreaOptions&) override {
            return true;
        }
        void area_end() override {}
        caliper_ui::VectorPointerScreen make_ptr() const {
            caliper_ui::VectorPointerScreen p;
            p.hovered = next_input.hovered;
            p.active = next_input.active;
            p.screen_pos = ImVec2(next_input.x, next_input.y);
            p.screen_delta = ImVec2(next_input.dx, next_input.dy);
            p.screen_press_origin = ImVec2(next_input.origin_x, next_input.origin_y);
            p.down = next_input.down.left;
            p.pressed = next_input.pressed.left;
            p.released = next_input.released.left;
            p.clicked = next_input.clicked.left;
            p.double_clicked = next_input.double_clicked.left;
            p.hit_enabled = next_input.hovered || next_input.active;
            return p;
        }
        caliper_ui::UiCanvasInput canvas_begin(std::string_view, float w, float h) override {
            last_canvas_w = std::max(1.0f, w);
            last_canvas_h = std::max(1.0f, h);
            surface.begin(nullptr, ImVec2(0.0f, 0.0f), ImVec2(last_canvas_w, last_canvas_h),
                          ImVec2(0.0f, 0.0f), make_ptr());
            return next_input;
        }
        std::string canvas_finish() override { return surface.finish(); }
        void canvas_unwind() override { surface.unwind(); }
        std::string canvas_hit() const override { return surface.live_hit_id(); }
        caliper_ui::UiCanvasInput canvas_input() const override { return next_input; }
        bool canvas_push_transform(std::string*) override { return surface.push_transform(); }
        bool canvas_pop_transform(std::string*) override { return surface.pop_transform(); }
        void canvas_reset_transform() override { surface.reset_transform(); }
        bool canvas_translate(float dx, float dy, std::string*) override {
            surface.translate(dx, dy);
            return true;
        }
        bool canvas_scale(float sx, float sy, std::string*) override {
            surface.scale(sx, sy);
            return true;
        }
        std::pair<float, float> canvas_to_local(float sx, float sy) const override {
            const ImVec2 p = surface.to_local(sx, sy);
            return {p.x, p.y};
        }
        std::pair<float, float> canvas_to_screen(float lx, float ly) const override {
            const ImVec2 p = surface.to_screen(lx, ly);
            return {p.x, p.y};
        }
        caliper_ui::UiGesturePointer gesture_pointer() const override {
            caliper_ui::UiGesturePointer ptr;
            ptr.valid = true;
            ptr.hovered = next_input.hovered;
            ptr.surface_active = next_input.active;
            ptr.local_x = next_input.x;
            ptr.local_y = next_input.y;
            ptr.screen_x = next_input.x;
            ptr.screen_y = next_input.y;
            ptr.surface_w = last_canvas_w;
            ptr.surface_h = last_canvas_h;
            ptr.left_down = next_input.down.left;
            ptr.left_pressed = next_input.pressed.left;
            ptr.left_released = next_input.released.left;
            return ptr;
        }
        void canvas_rect_filled(float, float, float, float, std::uint32_t color) override {
            rect_colors.push_back(color);
        }
        void canvas_text(float, float, std::string_view text, std::uint32_t, bool) override {
            texts.emplace_back(text);
        }
        bool canvas_text_ex(float, float, std::string_view text, std::uint32_t,
                            const caliper_ui::UiCanvasTextOptions&, bool, std::string*) override {
            texts.emplace_back(text);
            return true;
        }
        void canvas_image(float, float y, float disp_w, float, int w, int h, const std::uint32_t* rgba, bool) override {
            if (w == 28 && h == 28) {
                digit_top = y;
                digit_size = disp_w;
                last_digit_rgba.assign(rgba, rgba + 28 * 28);
            } else {
                ++map_images;
                map_w = w;
                map_h = h;
                last_map_rgba.assign(rgba, rgba + static_cast<std::size_t>(w * h));
            }
        }
    } backend;

    caliper_ui::UiFrameInput input;
    input.width = 640.0f;
    input.height = 520.0f;
    input.dt = 1.0f / 60.0f;
    input.run_state = "running";
    input.step = 100;
    input.cursor.live = true;
    input.cursor.step = 100;
    input.cursor.latest = 100;
    input.series["loss"] = {{99.0}, {0.25}};
    // 6x6 cover gives 23x23 = 529 positions across 17 batches of up to 32 rows.
    input.states = {{"cover_index", 3}, {"cover_width", 6}, {"cover_height", 6}, {"probe_digit", 0}, {"probe_x", 11}, {"probe_y", 11}};
    for (int page = 0; page < 8; ++page) {
        std::vector<double> vals(64 * 784, 0.2);
        if (page == 0) {
            for (int i = 0; i < 784; ++i) vals[static_cast<std::size_t>(i)] = (i % 28 == 14) ? 0.9 : 0.1;
            for (int i = 0; i < 784; ++i) vals[784u + static_cast<std::size_t>(i)] = (i / 28 == 14) ? 0.95 : 0.05;
        }
        input.tensors["images_" + std::to_string(page)] = {{64, 784}, "f32", std::move(vals)};
    }
    input.tensors["labels"] = {{2}, "f32", {3.0, 8.0}};

    std::uint64_t gen = 0;
    auto answer = [&](const caliper_ui::UiCommandCall& cmd, std::int64_t step, double true_prob, int true_cls) {
        const auto& bytes = *cmd.buffers.at("values");
        const std::size_t rows = bytes.size() / (784u * sizeof(float));
        std::vector<double> paired(rows * 795u, 0.0);
        for (std::size_t r = 0; r < rows; ++r) {
            const std::size_t base = r * 795u;
            paired[base] = static_cast<double>(step);
            for (std::size_t i = 0; i < 784u; ++i) {
                float f = 0.0f;
                std::memcpy(&f, bytes.data() + (r * 784u + i) * sizeof(float), sizeof(float));
                paired[base + 1u + i] = static_cast<double>(f);
            }
            const double vary = std::clamp(true_prob - 0.25 * (static_cast<double>(r) / 32.0), 0.05, 0.95);
            const double rem = (1.0 - vary) / 9.0;
            for (int c = 0; c < 10; ++c)
                paired[base + 785u + static_cast<std::size_t>(c)] = (c == true_cls) ? vary : rem;
        }
        caliper_ui::UiTensorData td;
        td.shape = {static_cast<std::int64_t>(rows), 795};
        td.dtype = "f32";
        td.values = std::move(paired);
        td.generation = ++gen;
        input.tensors["eval_result"] = std::move(td);
    };

    auto step_frame = [&]() {
        backend.clear_frame();
        ++input.frame;
        const auto out = vm.frame(input, backend);
        REQUIRE_MESSAGE(out.ok(), out.error.message);
        for (const auto& w : out.state_writes) input.states[w.id] = w.value;
        return out;
    };

    // Complete initial 17-batch scan for digit 0 at step 100.
    for (;;) {
        const auto out = step_frame();
        if (input.states.value("completed", 0) == 529) break;
        REQUIRE(out.commands.size() == 1u);
        answer(out.commands[0], 100, 0.90, 3);
    }
    REQUIRE(input.states.at("completed").get<int>() == 529);
    REQUIRE(backend.map_images == 1);
    REQUIRE(backend.map_w == 23);
    REQUIRE(backend.map_h == 23);
    const auto digit0_map_rgba = backend.last_map_rgba;
    const std::size_t settled_rects = backend.rect_colors.size();
    // The image of digit 0 has a bright column and the image of digit 1 a bright row. The cover does not reach the last
    // row or the last column.
    const auto draws_the_row = [&] {
        const auto& pixels = backend.last_digit_rgba;
        const auto ground = pixels[27 * 28 + 27];
        return pixels[14 * 28 + 27] != ground && pixels[27 * 28 + 14] == ground;
    };
    REQUIRE_FALSE(draws_the_row());
    REQUIRE(input.states.at("retained") == false);
    REQUIRE(input.states.at("score_step") == 100);
    std::array<double, 10> digit0_scores{};
    for (std::size_t c = 0; c < 10; ++c) digit0_scores[c] = input.states.at("score_" + std::to_string(c)).get<double>();

    // Switch to probe_digit = 1 with a 10x10 cover (19x19 = 361 positions, 12 batches) while live training
    // advances model_step on EVERY single batch frame. The scan must never reset completed to 0 mid-scan,
    // must keep digit 0's 23x23 complete map on screen across all 12 in-flight frames, and must swap to the
    // 19x19 complete map in one frame on completion.
    input.states["probe_digit"] = 1;
    input.states["cover_width"] = 10;
    input.states["cover_height"] = 10;
    input.states["cover_index"] = 0;

    int prev_completed = -1;
    for (std::int64_t b = 0; ; ++b) {
        const std::int64_t cur_step = 101 + b;
        input.step = cur_step;
        input.cursor.step = cur_step;
        input.cursor.latest = cur_step;
        input.series["loss"] = {{static_cast<double>(cur_step - 1)}, {0.20}};

        const auto out = step_frame();
        const int comp = input.states.at("completed").get<int>();
        CHECK(comp >= prev_completed);
        prev_completed = comp;
        REQUIRE(backend.map_images == 1);
        if (comp < 361) {
            CHECK(backend.map_w == 23);
            CHECK(backend.map_h == 23);
            CHECK(backend.last_map_rgba == digit0_map_rgba);
            CHECK(draws_the_row());
            // The first request holds the selected position. The old scores stay until its reply.
            CHECK(input.states.at("retained") == (comp == 0));
            CHECK(input.states.at("score_step") == (comp == 0 ? 100 : 101));
            for (std::size_t c = 0; c < 10; ++c)
                CHECK(input.states.at("score_" + std::to_string(c)) ==
                      doctest::Approx(comp == 0 ? digit0_scores[c] : c == 8 ? 0.60 : 0.40 / 9.0));
            CHECK(backend.rect_colors.size() == settled_rects + 2u);
            CHECK(std::any_of(backend.texts.begin(), backend.texts.end(),
                              [](const std::string& t) { return t.find("/361") != std::string::npos; }));
            REQUIRE(out.commands.size() == 1u);
            answer(out.commands[0], cur_step, 0.60, 8);
        } else {
            CHECK(comp == 361);
            CHECK(backend.map_w == 19);
            CHECK(backend.map_h == 19);
            CHECK(backend.rect_colors.size() == settled_rects);
            break;
        }
    }

    // Test mid-scan detach followed by reattach at BOTH a lower step (20) and a higher step (180):
    // partial detached batches must be discarded without mixing runs or stalling, while keeping the last
    // complete shown_map on screen throughout.
    for (const std::int64_t reattach_step : {std::int64_t{20}, std::int64_t{180}}) {
        CAPTURE(reattach_step);
        // Start a 22x22 cover scan (7x7 = 49 cells, 2 batches) or 20x20 cover scan (9x9 = 81 cells, 3 batches).
        input.states["cover_width"] = (reattach_step == 20) ? 22 : 20;
        input.states["cover_height"] = (reattach_step == 20) ? 22 : 20;
        const int expected_w = (reattach_step == 20) ? 7 : 9;
        const int expected_total = expected_w * expected_w;

        // Answer batch 1 at step 120 so 32 partial cells exist before detach.
        input.step = 120;
        input.cursor.step = 120;
        input.cursor.latest = 120;
        input.series["loss"] = {{119.0}, {0.15}};
        auto partial_out = step_frame();
        REQUIRE(partial_out.commands.size() == 1u);
        answer(partial_out.commands[0], 120, 0.25, 8);
        partial_out = step_frame();
        REQUIRE(input.states.at("completed").get<int>() == 32);

        // Detach mid-scan: drops partial scan, sends nothing, hides recompute bar, and keeps prior complete map.
        const auto prior_rgba = backend.last_map_rgba;
        const int prior_w = backend.map_w;
        input.run_state.reset();
        const auto detached_out = step_frame();
        CHECK(detached_out.commands.empty());
        CHECK(input.states.at("completed").get<int>() == 0);
        CHECK(input.states.at("retained").get<bool>());
        CHECK(backend.map_w == prior_w);
        CHECK(backend.last_map_rgba == prior_rgba);
        CHECK(backend.rect_colors.size() == settled_rects);

        // Reattach directly in "paused" at reattach_step (without passing through "none"):
        // must re-evaluate all positions cleanly on reattach_step with zero stall and zero mixed cells.
        input.run_state = "paused";
        input.step = reattach_step;
        input.cursor.step = reattach_step;
        input.cursor.latest = reattach_step;
        input.series["loss"] = {{static_cast<double>(reattach_step - 1)}, {0.12}};
        for (;;) {
            const auto out = step_frame();
            const int comp = input.states.at("completed").get<int>();
            if (comp < expected_total) {
                CHECK(backend.map_w == prior_w);
                CHECK(backend.last_map_rgba == prior_rgba);
                REQUIRE(out.commands.size() == 1u);
                answer(out.commands[0], reattach_step, 0.85, 8);
            } else {
                CHECK(comp == expected_total);
                CHECK(backend.map_w == expected_w);
                CHECK(input.states.at("scan_step").get<int>() == reattach_step);
                CHECK(input.states.at("score_step").get<int>() == reattach_step);
                CHECK(out.commands.empty());
                break;
            }
        }
    }

    // Run restart via run_state = "none" while cursor.latest still holds the prior run's high step (180),
    // including a corner-handle cover resize from 20x20 to 19x19 (10x10 = 100 cells) during "none":
    // must clear shown_map without latching scan_min_step = 180 or sending a stale batch, and must complete
    // cleanly once the new run emits step 0 in "running".
    input.cursor.live = true;
    input.run = "second";
    input.run_state = "none";
    const auto none_out = step_frame();
    CHECK(none_out.commands.empty());
    CHECK(backend.map_images == 0);
    CHECK(input.states.at("completed").get<int>() == 0);
    REQUIRE(backend.digit_size > 0.0f);

    const float cell = backend.digit_size / 28.0f;
    const int px_now = input.states.at("probe_x").get<int>();
    const int py_now = input.states.at("probe_y").get<int>();
    const float corner_x0 = static_cast<float>(px_now + 20) * cell;
    const float corner_y0 = backend.digit_top + static_cast<float>(py_now + 20) * cell;
    const float corner_x1 = static_cast<float>(px_now + 19) * cell;
    const float corner_y1 = backend.digit_top + static_cast<float>(py_now + 19) * cell;

    backend.next_input = {};
    backend.next_input.hovered = true;
    backend.next_input.active = true;
    backend.next_input.x = corner_x0;
    backend.next_input.y = corner_y0;
    backend.next_input.down.left = true;
    backend.next_input.pressed.left = true;
    CHECK(step_frame().commands.empty());

    backend.next_input.x = corner_x1;
    backend.next_input.y = corner_y1;
    backend.next_input.pressed.left = false;
    backend.next_input.dragging = true;
    CHECK(step_frame().commands.empty());
    REQUIRE(input.states.at("cover_width").get<int>() == 19);
    REQUIRE(input.states.at("cover_height").get<int>() == 19);

    backend.next_input.down.left = false;
    backend.next_input.dragging = false;
    backend.next_input.released.left = true;
    backend.next_input.active = false;
    CHECK(step_frame().commands.empty());
    backend.next_input = {};
    REQUIRE(input.states.at("cover_width").get<int>() == 19);
    REQUIRE(input.states.at("cover_height").get<int>() == 19);

    input.run_state = "running";
    input.step = 0;
    input.cursor.step = 0;
    input.cursor.latest = 0;
    input.series["loss"] = {{0.0}, {2.30}};
    for (;;) {
        const auto out = step_frame();
        const int comp = input.states.at("completed").get<int>();
        if (comp < 100) {
            REQUIRE(out.commands.size() == 1u);
            answer(out.commands[0], 0, 0.70, 8);
        } else {
            CHECK(comp == 100);
            CHECK(backend.map_images == 1);
            CHECK(backend.map_w == 10);
            CHECK(input.states.at("scan_step").get<int>() == 0);
            CHECK(input.states.at("score_step").get<int>() == 0);
            break;
        }
    }
    const auto step0_rgba = backend.last_map_rgba;

    // In-attachment live step reset (StepHistory::new_epoch without "none" or nil) mid-scan:
    // advance to step 300, answer batch 1 (32/100 partial cells), then reset cursor.latest to step 1
    // while run_state stays "running". Must retain step0_rgba without blanking and finish all 100 cells at step 1.
    input.step = 300;
    input.cursor.step = 300;
    input.cursor.latest = 300;
    input.series["loss"] = {{299.0}, {0.08}};
    auto step300_out = step_frame();
    REQUIRE(step300_out.commands.size() == 1u);
    answer(step300_out.commands[0], 300, 0.30, 8);
    step300_out = step_frame();
    REQUIRE(input.states.at("completed").get<int>() == 32);
    CHECK(backend.last_map_rgba == step0_rgba);

    input.step = 1;
    input.cursor.step = 1;
    input.cursor.latest = 1;
    input.series["loss"] = {{0.0}, {2.10}};
    for (;;) {
        const auto out = step_frame();
        const int comp = input.states.at("completed").get<int>();
        if (comp < 100) {
            CHECK(backend.map_images == 1);
            CHECK(backend.last_map_rgba == step0_rgba);
            REQUIRE(out.commands.size() == 1u);
            answer(out.commands[0], 1, 0.92, 0);
        } else {
            CHECK(comp == 100);
            CHECK(backend.map_images == 1);
            CHECK(backend.map_w == 10);
            CHECK(backend.last_map_rgba != step0_rgba);
            CHECK(input.states.at("scan_step").get<int>() == 1);
            CHECK(input.states.at("score_step").get<int>() == 1);
            break;
        }
    }

}
