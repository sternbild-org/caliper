#include <doctest/doctest.h>

#include "runtime/interface_engine/ui_vm.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

// The training chart updates cursor values when the source data changes and does not repeat unchanged writes.

namespace {

struct Backend final : caliper_ui::UiBackend {
    void text(std::string_view, bool, bool) override {}
    bool button(std::string_view, float, float) override { return false; }
    std::pair<double, bool> slider(std::string_view, double v, double, double) override { return {v, false}; }
    std::pair<bool, bool> checkbox(std::string_view, bool v) override { return {v, false}; }
    bool plot_begin(std::string_view, const caliper_ui::UiPlotOptions&) override { return true; }
    void plot_line(std::string_view, const double*, const double*, std::size_t) override {}
    void plot_scatter(std::string_view, const double*, const double*, std::size_t,
                      const caliper_ui::UiPlotSpec&) override {}
    void plot_finish() override {}
};

std::string read_piece() {
    const auto path = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT) / "examples/mnist/pieces/robustness_chart/2/ui.luau";
    std::ifstream in(path, std::ios::binary);
    REQUIRE_MESSAGE(in.good(), path.string());
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

// 1,024 probe steps of history, the depth of probe.logits, for each of the three series.
caliper_ui::UiSeriesData series(double level) {
    caliper_ui::UiSeriesData s;
    for (int k = 0; k < 1024; ++k) {
        s.x.push_back(2.0 * (k + 1));
        s.y.push_back(level + 0.0001 * k);
    }
    return s;
}

struct Chart {
    caliper_ui::UiVm vm;
    Backend backend;
    caliper_ui::UiFrameInput input;
    std::vector<caliper_ui::UiStateWrite> writes;

    Chart() {
        REQUIRE_MESSAGE(vm.load(read_piece()), vm.diagnostic().message);
        input.panel_id = "robustness_chart";
        input.width = 900.0f;
        input.height = 300.0f;
        input.series["natural"] = series(0.9);
        input.series["random"] = series(0.8);
        input.series["worst"] = series(0.5);
        input.cursor.has_history = true;
        input.cursor.live = false;
        input.cursor.step = 100;
        input.cursor.latest = 2048;
    }

    void frame() {
        ++input.frame;
        auto out = vm.frame(input, backend);
        REQUIRE_MESSAGE(out.ok(), out.error.message);
        writes = out.state_writes;
        for (const auto& w : out.state_writes) input.states[w.id] = w.value;
    }
};

}  // namespace

TEST_CASE("robustness chart: the values at the cursor step are the last probe-step values at or before it") {
    Chart c;
    c.frame();
    // Step 100 is the probe step 100, the 50th point of each series.
    CHECK(c.input.states.at("sr_acc_natural").get<double>() == c.input.series.at("natural").y[49]);
    CHECK(c.input.states.at("sr_acc_random").get<double>() == c.input.series.at("random").y[49]);
    CHECK(c.input.states.at("sr_acc_worst").get<double>() == c.input.series.at("worst").y[49]);
    CHECK(c.input.states.at("sr_acc_step").get<double>() == 100.0);
    // Step 101 lies between probe steps, so the value of step 100 stays.
    c.input.cursor.step = 101;
    c.frame();
    CHECK(c.input.states.at("sr_acc_step").get<double>() == 100.0);
}

TEST_CASE("robustness chart: the frames after a change of step write no state") {
    Chart c;
    c.frame();
    // One unchanged frame proves the rule. The script writes only when the values at the cursor change
    // (cached_key in ui.luau) and counts no frames.
    c.frame();
    CHECK(c.writes.empty());
    c.input.cursor.step = 400;
    c.frame();
    CHECK_FALSE(c.writes.empty());
    c.frame();
    CHECK(c.writes.empty());
}

TEST_CASE("robustness chart: a grid value first appears at its published step") {
    Chart c;
    // The grid accuracy is the Scores panel's pass, published as two states.
    c.input.states["sr_grid_step"] = 400;
    c.input.states["sr_grid_value"] = 0.35;
    c.frame();
    CHECK(c.input.states.at("sr_acc_grid").get<double>() == -1.0);  // the grid point is after step 100
    c.input.cursor.step = 400;
    c.frame();
    CHECK(c.input.states.at("sr_acc_grid").get<double>() == 0.35);
}

TEST_CASE("robustness chart: a grid value counts only for the run of its pass") {
    Chart c;
    c.input.states["sr_grid_step"] = 100;
    c.input.states["sr_grid_value"] = 0.35;
    c.input.states["sr_grid_run"] = "first";
    c.input.run = "first";
    c.frame();
    CHECK(c.input.states.at("sr_acc_grid").get<double>() == 0.35);
    c.input.run = "second";
    c.frame();
    CHECK(c.input.states.at("sr_acc_grid").get<double>() == -1.0);
}

TEST_CASE("robustness chart: the cursor reads the published pass even when the script supplies a grid series") {
    Chart c;
    // The grid pass of the Scores panel published its value at step 200. A grid series of the script is not bound.
    c.input.series["grid"] = caliper_ui::UiSeriesData{{400.0}, {0.35}};
    c.input.states["sr_grid_step"] = 200;
    c.input.states["sr_grid_value"] = 0.4;
    c.frame();
    // The cursor at step 100 is before the point, at 300 and 400 after it.
    CHECK(c.input.states.at("sr_acc_grid").get<double>() == -1.0);
    c.input.cursor.step = 300;
    c.frame();
    CHECK(c.input.states.at("sr_acc_grid").get<double>() == 0.4);
    c.input.cursor.step = 400;
    c.frame();
    CHECK(c.input.states.at("sr_acc_grid").get<double>() == 0.4);
    c.input.cursor.step = 100;
    c.frame();
    CHECK(c.input.states.at("sr_acc_grid").get<double>() == -1.0);
}

TEST_CASE("robustness chart: a same-length correction updates the cursor value") {
    Chart c;
    c.frame();
    c.input.series["natural"].y[49] = 0.42;
    c.frame();
    CHECK(c.input.states.at("sr_acc_natural").get<double>() == 0.42);
    c.input.series["natural"].x[49] = 101.0;
    c.frame();
    CHECK(c.input.states.at("sr_acc_natural").get<double>() == c.input.series.at("natural").y[48]);
}

TEST_CASE("robustness chart: a grid pass does not change the series step label") {
    Chart c;
    c.input.cursor.step = 101;
    c.input.states["sr_grid_step"] = 101;
    c.input.states["sr_grid_value"] = 0.4;
    c.frame();
    CHECK(c.input.states.at("sr_acc_step").get<double>() == 100.0);
    CHECK(c.input.states.at("sr_acc_grid").get<double>() == 0.4);
}
