// A window of Class Separation shows the steps of the run that another window observed.
#include "runtime/interface_engine/ui_vm.h"
#include "../../support/interface_engine/mnist_panels.h"
#include "../../support/interface_engine/recording_backend.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using caliper_ui::test::read_text_file;
using caliper_ui::test::RecordingBackend;

TEST_CASE("ui_piece: a window of Class Separation that opens late shows the early steps of the run") {
    struct Window : RecordingBackend {
        void canvas_text(float, float, std::string_view text, std::uint32_t, bool mono) override {
            RecordingBackend::text(text, false, mono);
        }
        std::pair<float, float> avail_size() override { return {2000.0f, 900.0f}; }   // the complete caption fits
    };
    const auto folder = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT) / "examples/mnist/pieces/mnist_class_axes";
    const auto source = read_text_file(std::filesystem::directory_iterator(folder)->path() / "ui.luau");
    caliper_ui::UiFrameInput input;
    input.width = 2000.0f;
    input.height = 900.0f;
    input.run = "first";
    std::vector<double> labels(512);
    for (std::size_t i = 0; i < labels.size(); ++i) labels[i] = static_cast<double>(i % 10);
    input.tensors["labels"] = {{512}, "f32", labels};
    // The network predicts 0 for each digit before step 80, and the true class from step 80.
    const auto at_step = [&](std::int64_t step) {
        std::vector<double> logits(5120, 0.0);
        for (std::size_t i = 0; i < 512; ++i) logits[i * 10 + (step < 80 ? 0 : i % 10)] = 9.0;
        input.tensors["logits"] = {{512, 10}, "f32", std::move(logits)};
        input.step = input.cursor.step = step;
        if (step > input.cursor.latest) input.cursor.latest = step, input.cursor.steps.push_back(step);
    };
    const auto caption = [&](caliper_ui::UiVm& vm) {
        Window window;
        ++input.frame;
        const auto out = vm.frame(input, window);
        REQUIRE_MESSAGE(out.ok(), out.error.message);
        for (const auto& write : out.state_writes) {
            CHECK((input.can_evaluate || write.id != "observed_steps"));
            input.states[write.id] = write.value;
        }
        for (const auto& call : window.calls)
            if (call.kind == "text" && call.label.find(" | ") != std::string::npos) return call.label;
        return std::string();
    };
    const auto open = [&](caliper_ui::UiVm& vm) { REQUIRE_MESSAGE(vm.load(source), vm.diagnostic().message); };
    const auto has = [](const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; };

    caliper_ui::UiVm app;
    open(app);
    for (std::int64_t step = 8; step <= 120; step += 8) at_step(step), caption(app);
    const std::string shown = caption(app);
    CHECK_MESSAGE(has(shown, "Early: 1@s80 0@s8 7@s80"), shown);
    CHECK_MESSAGE(has(shown, "4-9@s80"), shown);

    // The page opens at the end of the run. It has the steps that the app window saw, and it writes none.
    const nlohmann::json stored = input.states;
    input.can_evaluate = false;
    input.app_evaluates = true;
    caliper_ui::UiVm page;
    open(page);
    CHECK(caption(page) == shown);
    // A held cursor names the steps up to it.
    input.cursor.live = false;
    at_step(72);
    const std::string held = caption(page);
    CHECK_MESSAGE(has(held, "Early: 0@s8 "), held);
    input.can_evaluate = true;
    CHECK(caption(app) == held);

    // A new script of the app window continues the stored steps.
    input.cursor.live = true;
    at_step(128);
    caliper_ui::UiVm later;
    open(later);
    CHECK(has(caption(later), "Early: 1@s80 0@s8 7@s80"));
    CHECK(has(caption(later), "4-9@s80"));
    CHECK(input.states.at("observed_steps")[1].get<std::string>().rfind("8 ", 0) == 0);

    // The steps belong to their run, and a record of another form adds nothing.
    input.can_evaluate = false;
    for (const bool other_run : {true, false}) {
        input.states = stored;
        input.run = other_run ? "second" : "first";
        if (!other_run) input.states["observed_steps"][1] = "x 8 y 16 -3 9 90000";
        caliper_ui::UiVm window;
        open(window);
        CHECK_FALSE(has(caption(window), "Early"));
    }
}
