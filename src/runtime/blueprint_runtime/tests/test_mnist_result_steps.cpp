#include "runtime/blueprint_runtime/tests/exemplar_test_support.h"
#include "runtime/catalog_providers/live_catalog.h"
#include "runtime/interface_engine/ui_vm.h"
#include "support/interface_engine/test_backend.h"

#include <caliper/live_views.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

struct Texts : caliper_ui::test::Backend {
    std::vector<std::string> lines;
    std::vector<std::string> plots;
    void text(std::string_view line, bool, bool) override { lines.emplace_back(line); }
    void canvas_text(float, float, std::string_view line, std::uint32_t, bool) override { lines.emplace_back(line); }
    bool plot_begin(std::string_view title, const caliper_ui::UiPlotOptions&) override {
        plots.emplace_back(title);
        return false;
    }
    std::pair<float, float> avail_size() override { return {960, 600}; }
    bool names(std::string_view subject, std::string_view step) const {
        return std::any_of(lines.begin(), lines.end(), [&](const auto& line) {
            return line.find(subject) != std::string::npos && line.find(step) != std::string::npos;
        });
    }
};

struct Publication {
    std::vector<std::int64_t> shape;
    std::vector<float> values;
    std::optional<std::int64_t> step;
    std::vector<std::int64_t> steps;
    std::uint64_t updates = 0;
};

struct Draw {
    caliper::SourceGate title;
    Texts text;
    caliper_ui::UiFrameResult result;
};

// Each draw resolves the shipped bindings at the session cursor before it runs the pinned piece.
struct MnistInstrument {
    const fs::path demo = CALIPER_EXAMPLES_DIR "/mnist";
    std::unique_ptr<caliper_builder::Session> session;
    caliper_builder::blueprint::Blueprint bp;
    std::shared_ptr<LiveCatalog> catalog;
    std::map<std::string, Publication> views;
    std::uint64_t frame = 0;

    explicit MnistInstrument(const std::string& name) {
        session = exemplar_test::open_test_session(fresh_dir("mnist-result-steps-" + name));
        ok(*session, "blueprint.new");
        ok(*session, "blueprint.set_text", {{"text", exemplar_test::read_text_file(
            demo / "instruments" / name / (name + ".blueprint.toml"))}});
        const auto document = session->displayed_open_blueprint();
        REQUIRE(document);
        bp = document->blueprint;
        session->history().select_run("mnist-result-steps");
        LiveCatalog::Options options;
        options.history = &session->history();
        catalog = std::make_shared<LiveCatalog>(options);
        REQUIRE(session->data_sources().set(caliper_builder::CatalogKind::live, catalog));
    }

    void load(caliper_ui::UiVm& vm, const std::string& program) const {
        const auto* p = bp.find_program(program);
        REQUIRE(p);
        REQUIRE(p->piece);
        const auto& piece = *p->piece;
        REQUIRE(vm.load(exemplar_test::read_text_file(
            demo / "pieces" / piece.name / std::to_string(piece.version) / "ui.luau")));
    }

    void put(const std::string& name, std::vector<std::int64_t> shape, std::vector<float> values,
             std::int64_t step, std::vector<std::int64_t> steps = {}) {
        auto& view = views[name];
        ++view.updates;
        view.shape = std::move(shape);
        view.values = std::move(values);
        view.step = step;
        view.steps = std::move(steps);
    }

    void publish() {
        std::vector<LiveCatalog::ViewFrame> frames;
        for (const auto& [name, view] : views) {
            LiveCatalog::ViewFrame f;
            f.name = name;
            f.kind = view.steps.empty() ? CALIPER_LIVE_KIND_HEATMAP : CALIPER_LIVE_KIND_SERIES;
            f.updates = view.updates;
            f.has_payload = true;
            f.shape = view.shape;
            f.data = reinterpret_cast<const std::uint8_t*>(view.values.data());
            f.payload_bytes = view.values.size() * sizeof(float);
            f.step = view.step;
            f.series_steps = view.steps;
            f.series_total = view.steps.size();
            frames.push_back(std::move(f));
        }
        catalog->apply(true, "mnist-result-steps", frames);
    }

    json state(const std::string& id) const {
        caliper_builder::blueprint::Reference ref;
        ref.kind = caliper_builder::blueprint::Reference::Kind::state;
        ref.target = id;
        return session->values().value(ref);
    }

    PreparedUi prepare(const std::string& panel) const {
        const auto* p = bp.find_panel(panel);
        REQUIRE(p);
        const auto resolved = session->resolve_displayed(panel);
        REQUIRE_MESSAGE(!resolved.error, resolved.error.message);
        return prepare_panel(bp, *p, resolved).ui;
    }

    Draw draw(const std::string& panel, caliper_ui::UiVm& vm, bool evaluate) {
        auto sources = prepare(panel);
        const auto cursor = session->history().cursor();
        REQUIRE(cursor.live);
        caliper_ui::UiFrameInput input;
        input.panel_id = panel;
        input.width = 960;
        input.height = 600;
        input.frame = ++frame;
        input.run = "mnist-result-steps";
        input.run_state = "running";
        input.can_evaluate = evaluate;
        input.cursor.live = cursor.live;
        input.cursor.step = cursor.step;
        input.cursor.latest = cursor.latest;
        input.cursor.has_history = true;
        for (const auto& s : bp.states) input.states[s.id] = state(s.id);
        input.bound_sources = std::move(sources.bound_sources);
        input.tensors = std::move(sources.tensors);
        input.series = std::move(sources.series);
        Draw out;
        out.title = caliper::source_gate(input.bound_sources);
        REQUIRE(out.title.complete());
        input.step = out.title.step;
        out.result = vm.frame(input, out.text);
        REQUIRE_MESSAGE(out.result.ok(), out.result.error.message);
        for (const auto& write : out.result.state_writes)
            ok(*session, "state.set", {{"id", write.id}, {"value", write.value}});
        return out;
    }

    static std::vector<float> request_values(const caliper_ui::UiCommandCall& call) {
        const auto buffer = call.buffers.find("values");
        if (buffer == call.buffers.end()) return call.args.at("values").get<std::vector<float>>();
        const auto& bytes = *buffer->second;
        REQUIRE(bytes.size() % sizeof(float) == 0);
        std::vector<float> values(bytes.size() / sizeof(float));
        std::memcpy(values.data(), bytes.data(), bytes.size());
        return values;
    }

    // The classification lane echoes the request pixels and the model step as the demo does.
    void answer(const caliper_ui::UiCommandCall& call, std::int64_t step, bool companions = false) {
        REQUIRE(call.name == "run.eval");
        const auto pixels = request_values(call);
        REQUIRE(pixels.size() % 784 == 0);
        const auto rows = pixels.size() / 784;
        std::vector<float> classification(rows * 795), probabilities(rows * 10, 0.03f), logits(rows * 10, 0.0f);
        for (std::size_t row = 0; row < rows; ++row) {
            classification[row * 795] = static_cast<float>(step);
            std::copy_n(pixels.begin() + row * 784, 784, classification.begin() + row * 795 + 1);
            probabilities[row * 10] = 0.73f;
            logits[row * 10] = 2.0f;
            std::copy_n(probabilities.begin() + row * 10, 10, classification.begin() + row * 795 + 785);
        }
        put("eval.classification", {static_cast<std::int64_t>(rows), 795}, std::move(classification), step);
        if (companions) {
            put("eval.probs", {static_cast<std::int64_t>(rows), 10}, std::move(probabilities), step);
            put("eval.output", {static_cast<std::int64_t>(rows), 10}, std::move(logits), step);
            put("eval.fc1.act", {static_cast<std::int64_t>(rows), 128}, std::vector<float>(rows * 128, 0.25f), step);
        }
        publish();
    }
};

const caliper::BoundSource& source(const PreparedUi& panel, const std::string& slot) {
    const auto found = std::find_if(panel.bound_sources.begin(), panel.bound_sources.end(),
                                    [&](const auto& bound) { return bound.slot == slot; });
    REQUIRE(found != panel.bound_sources.end());
    return *found;
}

}  // namespace

TEST_CASE("Class Separation names the probe step beside the prediction when batch history is newer") {
    MnistInstrument instrument("class_separation");
    caliper_ui::UiVm inspector;
    instrument.load(inspector, "digit_inspector_ui");
    // The shipped probe contains 512 digits, each with ten logits and 784 image pixels.
    std::vector<float> logits(512 * 10, 0);
    for (int digit = 0; digit < 512; ++digit) logits[digit * 10 + 2] = 2;
    instrument.put("probe.class_separation.logits", {512, 10}, std::move(logits), 388);
    instrument.put("probe.class_separation.labels", {1, 512}, std::vector<float>(512, 3), 0);
    instrument.put("probe.class_separation.images", {512, 784}, std::vector<float>(512 * 784, 0.25f), 0);
    instrument.put("accuracy", {2}, {0.5f, 0.75f}, 399, {100, 399});
    instrument.put("loss", {2}, {0.75f, 0.5f}, 399, {100, 399});
    instrument.publish();
    const auto panel = instrument.prepare("digit_inspector");
    REQUIRE(source(panel, "logits").step);
    const auto probe_step = *source(panel, "logits").step;
    CHECK(probe_step == 388);
    CHECK(source(panel, "accuracy").step == 399);
    const auto drawn = instrument.draw("digit_inspector", inspector, false);
    REQUIRE(drawn.title.step == 399);
    CAPTURE(drawn.text.lines);
    CAPTURE(drawn.text.plots);
    const std::string step = "step " + std::to_string(probe_step);
    CHECK(drawn.text.names("Pred", step));
    CHECK(std::any_of(drawn.text.plots.begin(), drawn.text.plots.end(), [&](const auto& title) {
        return title.find("Confusion") != std::string::npos && title.find(step) != std::string::npos;
    }));
}

TEST_CASE("Decision Boundary names the retained curve and blend steps during the next scan") {
    MnistInstrument instrument("decision_boundary");
    caliper_ui::UiVm boundary;
    instrument.load(boundary, "morph_stage_ui");
    // The demo atlas has 80 digits in ten rows and eight columns.
    instrument.put("program.probe_digit_bank", {280, 224}, std::vector<float>(80 * 784, 0.25f), 108);
    std::vector<float> metadata(80 * 4);
    for (int digit = 0; digit < 80; ++digit) {
        metadata[digit * 4] = metadata[digit * 4 + 1] = static_cast<float>(digit / 8);
        metadata[digit * 4 + 2] = 0.73f;
        metadata[digit * 4 + 3] = static_cast<float>(digit);
    }
    instrument.put("program.probe_digit_meta", {80, 4}, std::move(metadata), 108);
    instrument.publish();
    auto drawn = instrument.draw("morph_stage", boundary, true);
    while (drawn.result.commands.empty()) drawn = instrument.draw("morph_stage", boundary, true);
    REQUIRE(drawn.result.commands.size() == 1);
    instrument.answer(drawn.result.commands.front(), 200, true);
    drawn = instrument.draw("morph_stage", boundary, true);
    REQUIRE_FALSE(instrument.state("flip_scan").empty());
    std::istringstream header(instrument.state("flip_scan")[1].get<std::string>());
    std::int64_t curve_step = -1;
    header >> curve_step;
    REQUIRE(curve_step == 200);
    const auto panel = instrument.prepare("morph_stage");
    CHECK(instrument.catalog->step("eval.classification") == curve_step);
    CHECK(panel.raw_sources.at("eval_result").step == curve_step);
    CHECK_FALSE(source(panel, "eval_result").step);
    REQUIRE(drawn.title.step == 108);
    const std::string curve_stamp = "step " + std::to_string(curve_step);
    CAPTURE(drawn.text.lines);
    CHECK(drawn.text.names("evals", curve_stamp));
    CHECK(drawn.text.names("Blend", curve_stamp));

    // A newer batch starts another scan while the complete curve stays on screen.
    REQUIRE(drawn.result.commands.size() == 1);
    instrument.put("loss", {1}, {0.5f}, 299, {299});
    instrument.put("accuracy", {1}, {0.75f}, 299, {299});
    instrument.answer(drawn.result.commands.front(), 300, true);
    drawn = instrument.draw("morph_stage", boundary, true);
    REQUIRE(drawn.result.commands.size() == 1);
    CHECK(MnistInstrument::request_values(drawn.result.commands.front()).size() > 784);
    REQUIRE(drawn.title.step == 108);
    CAPTURE(drawn.text.lines);
    CHECK(drawn.text.names("Curve", curve_stamp));
    CHECK(drawn.text.names("alpha", "step 300"));
}

TEST_CASE("Digit Occlusion names every model step of a complete map and the selected score") {
    MnistInstrument instrument("digit_occlusion");
    caliper_ui::UiVm stage, scores;
    instrument.load(stage, "probe_stage_ui");
    instrument.load(scores, "probe_scores_ui");
    instrument.put("program.probe_labels", {512}, std::vector<float>(512, 0), 80);
    for (int page = 0; page < 8; ++page)
        instrument.put("program.probe_images_" + std::to_string(page), {64, 784},
                       std::vector<float>(64 * 784, 0.25f), 80);
    instrument.put("loss", {1}, {0.5f}, 79, {79});
    instrument.publish();
    auto drawn = instrument.draw("probe_stage", stage, true);
    std::size_t requests = 0;
    // The shipped six-pixel cover has 23 by 23 valid positions.
    const int positions = (29 - instrument.state("cover_width").get<int>()) *
                          (29 - instrument.state("cover_height").get<int>());
    while (instrument.state("completed").get<int>() != positions) {
        REQUIRE(drawn.result.commands.size() == 1);
        instrument.answer(drawn.result.commands.front(), requests++ == 0 ? 100 : 200);
        drawn = instrument.draw("probe_stage", stage, true);
    }
    CHECK(requests == 17);  // Sixteen full 32-position requests and the 17 remaining positions.
    REQUIRE_FALSE(instrument.state("shown_map").empty());
    CHECK(instrument.state("score_step") == 100);
    CHECK(instrument.catalog->step("eval.classification") == 200);
    const auto panel = instrument.prepare("probe_stage");
    CHECK(panel.raw_sources.at("eval_result").step == 200);
    CHECK_FALSE(source(panel, "eval_result").step);
    REQUIRE(drawn.title.step == 80);
    CAPTURE(drawn.text.lines);
    CHECK(drawn.text.names("steps", "100 to 200"));
    const auto selected = instrument.draw("probe_scores", scores, false);
    REQUIRE(selected.title.step == 80);
    CHECK(source(instrument.prepare("probe_scores"), "labels").step == 80);
    CAPTURE(selected.text.lines);
    CHECK(selected.text.names("Selected Position", "step 100"));
}
