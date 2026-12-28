// Both panels of Decision Boundary show the scan of the window that evaluates.
#include "runtime/interface_engine/ui_vm.h"
#include "../../support/interface_engine/mnist_panels.h"
#include "../../support/interface_engine/recording_backend.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using caliper_ui::test::read_text_file;
using caliper_ui::test::RecordingBackend;

TEST_CASE("ui_piece: both panels of Decision Boundary show the scan of the window that evaluates") {
    // Records the texts and presses the button with one label.
    struct Window : RecordingBackend {
        std::string press;
        bool button(std::string_view label, float width, float height) override {
            RecordingBackend::button(label, width, height);
            return label == press;
        }
        void canvas_text(float, float, std::string_view text, std::uint32_t, bool mono) override {
            RecordingBackend::text(text, false, mono);
        }
    };
    const auto folder = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT) / "examples/mnist/pieces";
    const auto source = [&](const char* piece) {
        return read_text_file(std::filesystem::directory_iterator(folder / piece)->path() / "ui.luau");
    };
    const std::string stage_source = source("morph_boundary_stage"), selector_source = source("morph_digit_selector");

    caliper_ui::UiFrameInput input;
    input.width = 940.0f;
    input.height = 720.0f;
    input.dt = 1.0f / 60.0f;
    input.run = "first";
    input.run_state = "running";
    // Digit 4 is black and digit 9 is white, thus a pixel of a linear blend is its alpha.
    std::vector<double> bank(280u * 224u, 0.0);
    std::fill(bank.begin() + 9 * 28 * 224, bank.end(), 1.0);
    input.tensors["bank"] = {{280, 224}, "f32", bank};
    input.tensors["meta"] = {{80, 4}, "f32", std::vector<double>(320, 0.5)};
    const auto at_step = [&](std::int64_t step) {
        input.step = input.cursor.step = input.cursor.latest = step;
        input.cursor.steps.push_back(step);
    };

    struct Shown { std::vector<std::string> texts; std::vector<double> alphas, chances; };
    const auto draw = [&](caliper_ui::UiVm& vm, const std::string& press = {}) {
        Window window;
        window.press = press;
        ++input.frame;
        const auto out = vm.frame(input, window);
        REQUIRE_MESSAGE(out.ok(), out.error.message);
        for (const auto& write : out.state_writes) input.states[write.id] = write.value;
        Shown shown;
        for (const auto& call : window.calls) {
            if (call.kind == "text") shown.texts.push_back(call.label);
            if (call.kind == "plot_line" && call.label.find('9') != std::string::npos) shown.alphas = call.xs, shown.chances = call.ys;
        }
        return std::make_pair(shown, out.commands);
    };
    const auto text_with = [](const Shown& shown, const std::string& part) {
        const auto found = std::find_if(shown.texts.begin(), shown.texts.end(),
                                        [&](const std::string& t) { return t.find(part) != std::string::npos; });
        return found == shown.texts.end() ? std::string() : found->substr(found->find(part) + part.size(), 6);
    };
    // The script answers an evaluation. The class changes between 4 and 9 at each alpha of `changes`.
    const auto answer = [&](const std::vector<caliper_ui::UiCommandCall>& commands, const std::vector<double>& changes) {
        std::size_t rows = 0;
        for (const auto& command : commands) {
            if (command.name != "run.eval") continue;
            const auto pixels = command.args.at("values").get<std::vector<double>>();
            rows = pixels.size() / 784;
            std::vector<double> result, probs, logits;
            for (std::size_t r = 0; r < rows; ++r) {
                const double alpha = pixels[r * 784] * 0.3081 + 0.1307;
                double distance = 1.0;
                bool nine = false;
                for (const double change : changes) {
                    distance = std::min(distance, std::fabs(alpha - change));
                    if (alpha > change) nine = !nine;
                }
                const double chance = 1.0 / (1.0 + std::exp((nine ? -20.0 : 20.0) * distance));
                result.push_back(static_cast<double>(*input.step));
                result.insert(result.end(), pixels.begin() + r * 784, pixels.begin() + (r + 1) * 784);
                for (int c = 0; c < 10; ++c) {
                    const double p = c == 9 ? chance : c == 4 ? 1.0 - chance : 0.0;
                    result.push_back(p);
                    probs.push_back(p);
                    logits.push_back(std::log(std::max(p, 1e-12)));
                }
            }
            const auto count = static_cast<std::int64_t>(rows);
            const auto generation = input.tensors["eval_result"].generation + 1;
            input.tensors["eval_result"] = {{count, 795}, "f32", std::move(result)};
            input.tensors["eval_result"].generation = generation;
            input.tensors["eval_probs"] = {{count, 10}, "f32", std::move(probs)};
            input.tensors["eval_output"] = {{count, 10}, "f32", std::move(logits)};
            input.tensors["eval_fc1"] = {{count, 128}, "f32", std::vector<double>(rows * 128, 0.5)};
        }
        return rows;
    };

    caliper_ui::UiVm app_stage, app_selector;
    REQUIRE(app_stage.load(stage_source));
    REQUIRE(app_selector.load(selector_source));
    const auto scan = [&](const std::vector<double>& changes) {
        for (;;) {
            REQUIRE(input.frame < 2000);
            const auto [shown, commands] = draw(app_stage);
            answer(commands, changes);
            if (text_with(shown, "Exact") != "" && text_with(shown, "at step ") == std::to_string(*input.step)) return shown;
        }
    };
    at_step(100);
    const Shown complete = scan({0.3});
    CHECK(text_with(complete, "a* = ") == "0.3000");
    CHECK(text_with(complete, "Pred ") == "9");
    CHECK(text_with(draw(app_selector).first, "alpha* ") == "0.3000");

    // The model changes, and the window stops to draw after the first reply of the next scan.
    at_step(101);
    while (answer(draw(app_stage).second, {0.7}) <= 1) REQUIRE(input.frame < 2000);

    // A page that cannot evaluate opens now. It shows the complete scan and not the newest reply.
    input.can_evaluate = false;
    caliper_ui::UiVm page_stage, page_selector;
    REQUIRE(page_stage.load(stage_source));
    REQUIRE(page_selector.load(selector_source));
    draw(page_stage);
    for (int i = 0; i < 3; ++i) {
        const auto [shown, commands] = draw(page_stage);
        CHECK(commands.empty());
        CHECK(text_with(shown, "a* = ") == "0.3000");
        CHECK(text_with(shown, "Pred ") == "9");
        CHECK(text_with(draw(page_selector).first, "alpha* ") == "0.3000");
        REQUIRE(shown.alphas.size() == complete.alphas.size());
        for (std::size_t k = 0; k < shown.alphas.size(); ++k) {
            CHECK(shown.alphas[k] == doctest::Approx(complete.alphas[k]));
            CHECK(shown.chances[k] == doctest::Approx(complete.chances[k]));
        }
    }

    // The app completes the next scan, and the open page follows it.
    input.can_evaluate = true;
    scan({0.3, 0.7});
    input.can_evaluate = false;
    CHECK(text_with(draw(page_stage).first, "a* = ") == "0.3000");
    CHECK(text_with(draw(page_selector).first, "flips ") == "2");

    // A press in the page selects a flip. Each panel of each window shows that flip.
    draw(page_stage, "Flip 2: 0.700 (9->4)");
    for (auto* stage : {&page_stage, &app_stage}) {
        input.can_evaluate = stage == &app_stage;
        CHECK(text_with(draw(*stage).first, "a* = ") == "0.7000");
    }
    for (auto* selector : {&page_selector, &app_selector}) CHECK(text_with(draw(*selector).first, "alpha* ") == "0.7000");

    // A window of the app that opens later starts with the stored scan.
    input.can_evaluate = true;
    caliper_ui::UiVm later;
    REQUIRE(later.load(stage_source));
    input.run_state = "none";
    draw(later);
    CHECK(text_with(draw(later).first, "a* = ") == "0.7000");

    // Every client can write a state. A record of another form changes nothing and stops no panel.
    const auto kept = input.states.at("flip_scan");
    for (const nlohmann::json& text : {"1 9 32 72 linear", "x", "", "1 -3 32 72 linear"}) {
        input.states["flip_scan"] = kept;
        input.states["flip_scan"][1] = text;
        CHECK(text_with(draw(page_stage).first, "a* = ") == "0.7000");
        draw(page_selector);
    }

    // The digit changes, and a page opens before the next scan ends. The score names its own blend and step.
    input.states["flip_scan"] = kept;
    input.states["morph_alpha"] = 0.48;
    CHECK(text_with(draw(page_stage).first, "alpha 0.4800  step ") == "");
    input.states["digit_a"] = 33;
    input.can_evaluate = false;
    caliper_ui::UiVm next_page;
    REQUIRE(next_page.load(stage_source));
    draw(next_page);
    CHECK(text_with(draw(next_page).first, "alpha 0.4800  step ") == "101");

    // The page of the app window says what the scan of the app window does. A preset there starts the next scan.
    input.states["digit_a"] = 32;
    input.run_state = "finished";
    input.app_evaluates = true;
    draw(page_stage);
    CHECK(text_with(draw(page_stage).first, "at step ") == "101");
    draw(page_selector, "3 -> 8");
    CHECK(input.states["digit_a"] == 24);
    draw(page_stage);
    const auto waiting = draw(page_stage);
    CHECK(waiting.second.empty());
    CHECK(text_with(waiting.first, "Scanning") == "...");
    CHECK(text_with(waiting.first, "Read-only") == "");
    // A scan of the same input at the same step stores the same text. The page takes it as complete.
    draw(page_selector, "4 -> 9");
    draw(page_selector, "Re-scan");
    CHECK(input.states["rescan_seq"] == 1);
    draw(page_stage);
    CHECK(text_with(draw(page_stage).first, "Exact") != "");
    input.app_evaluates = false;
    CHECK(text_with(draw(page_stage).first, "Read-only") != "");
}
