#include "runtime/blueprint_runtime/tests/exemplar_test_support.h"
#include "runtime/catalog_providers/live_catalog.h"
#include "runtime/interface_engine/ui_vm.h"
#include "support/interface_engine/test_backend.h"

#include <caliper/live_views.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

struct Scores : caliper_ui::test::Backend {
    std::vector<std::string> lines;
    void text(std::string_view line, bool, bool) override { lines.emplace_back(line); }
    std::pair<float, float> avail_size() override { return {320, 240}; }
    void check(const std::string& line) const {
        CAPTURE(lines);
        CHECK(std::find(lines.begin(), lines.end(), line) != lines.end());
    }
};

LiveCatalog::ViewFrame view(const std::string& name, const std::vector<float>& values,
                            std::vector<std::int64_t> steps = {}) {
    LiveCatalog::ViewFrame frame;
    frame.name = name;
    frame.kind = steps.empty() ? CALIPER_LIVE_KIND_HEATMAP : CALIPER_LIVE_KIND_SERIES;
    frame.updates = 1;
    frame.has_payload = true;
    frame.shape = {static_cast<std::int64_t>(values.size())};
    frame.data = reinterpret_cast<const std::uint8_t*>(values.data());
    frame.payload_bytes = values.size() * sizeof(float);
    if (!steps.empty()) {
        frame.step = steps.back();
        frame.series_total = steps.size();
        frame.series_steps = std::move(steps);
    }
    return frame;
}

}  // namespace

TEST_CASE("Spatial Robustness scores match the last sample of each chart line at the cursor") {
    const fs::path demo = CALIPER_EXAMPLES_DIR "/mnist";
    auto session = exemplar_test::open_test_session(fresh_dir("robustness-live-accuracy"));
    ok(*session, "blueprint.new");
    ok(*session, "blueprint.set_text", {{"text", exemplar_test::read_text_file(
        demo / "instruments/spatial_robustness/spatial_robustness.blueprint.toml")}});
    const auto document = session->displayed_open_blueprint();
    REQUIRE(document);
    const auto& bp = document->blueprint;
    const auto* program = bp.find_program("probe_scores_ui");
    REQUIRE(program);
    REQUIRE(program->piece);
    const auto& piece = *program->piece;
    caliper_ui::UiVm vm;
    REQUIRE(vm.load(exemplar_test::read_text_file(demo / "pieces" / piece.name / std::to_string(piece.version) / "ui.luau")));

    auto& history = session->history();
    LiveCatalog::Options options;
    options.history = &history;
    auto catalog = std::make_shared<LiveCatalog>(options);
    REQUIRE(session->data_sources().set(caliper_builder::CatalogKind::live, catalog));
    const std::vector<float> natural{.096f, .823f, .951f}, random{.094f, .513f, .602f}, worst{.014f, .214f, .318f};
    std::vector<LiveCatalog::ViewFrame> views{
        view("robust.natural", natural, {0, 100, 400}),
        view("robust.random", random, {0, 100, 398}),
        view("robust.worst10", worst, {0, 100, 396})};
    // The panel needs all eight pages of 64 probe digits and their labels before it draws the scores.
    const std::vector<float> labels(512), images(64 * 784);
    views.push_back(view("program.probe_labels", labels));
    for (int page = 0; page < 8; ++page) {
        views.push_back(view("program.probe_images_" + std::to_string(page), images));
        views.back().shape = {64, 784};
    }
    catalog->apply(true, "run", views);

    caliper_ui::UiFrameInput input;
    input.panel_id = "probe_scores";
    input.can_evaluate = false;
    input.width = 960;
    input.height = 600;
    auto prepare = [&](const std::string& id) {
        return prepare_panel(bp, *bp.find_panel(id), session->resolve_displayed(id)).ui;
    };
    auto draw = [&] {
        const auto cursor = history.cursor();
        const auto chart = prepare("robustness_chart");
        auto scores = prepare(input.panel_id);
        for (const std::string slot : {"natural", "random", "worst"}) {
            CAPTURE(slot);
            const auto& series = chart.series.at(slot);
            const auto& tensor = scores.tensors.at(slot);
            REQUIRE(tensor.values.size() == (cursor.live ? series.y.size() : 1));
            REQUIRE_FALSE(series.y.empty());
            CHECK(tensor.values.back() == series.y.back());
            const auto& bound = scores.bound_sources;
            const auto source = std::find_if(bound.begin(), bound.end(), [&](const auto& s) { return s.slot == slot; });
            REQUIRE(source != bound.end());
            CHECK(source->step == series.x.back());
        }
        input.tensors = std::move(scores.tensors);
        input.bound_sources = std::move(scores.bound_sources);
        input.cursor.live = cursor.live;
        input.cursor.step = cursor.step;
        input.cursor.latest = cursor.latest;
        input.cursor.has_history = true;
        ++input.frame;
        Scores backend;
        const auto out = vm.frame(input, backend);
        REQUIRE_MESSAGE(out.ok(), out.error.message);
        return backend;
    };

    REQUIRE(history.cursor().live);
    const auto live = draw();
    live.check("At step 400");
    live.check("Natural: 95.1%");
    live.check("Random: 60.2%");
    live.check("Worst of 10: 31.8%");

    ok(*session, "cursor.set", {{"step", 100}});
    REQUIRE_FALSE(history.cursor().live);
    const auto held = draw();
    held.check("At step 100");
    held.check("Natural: 82.3%");
    held.check("Random: 51.3%");
    held.check("Worst of 10: 21.4%");
}
