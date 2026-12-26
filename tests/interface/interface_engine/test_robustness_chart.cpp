#include <doctest/doctest.h>

#include "runtime/interface_engine/ui_vm.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

// The accuracies of Spatial Robustness. The training chart draws them over the steps, and the Scores panel gives them at
// the cursor of its window. Two windows of one session can have two cursors, and their states are the same.

namespace {

struct Backend final : caliper_ui::UiBackend {
    std::vector<std::string> texts;
    std::vector<std::pair<double, double>> grid_marks;

    void text(std::string_view content, bool, bool) override { texts.emplace_back(content); }
    bool button(std::string_view, float, float) override { return false; }
    std::pair<double, bool> slider(std::string_view, double v, double, double) override { return {v, false}; }
    std::pair<bool, bool> checkbox(std::string_view, bool v) override { return {v, false}; }
    bool plot_begin(std::string_view, const caliper_ui::UiPlotOptions&) override { return true; }
    void plot_line(std::string_view, const double*, const double*, std::size_t) override {}
    void plot_scatter(std::string_view label, const double* x, const double* y, std::size_t count,
                      const caliper_ui::UiPlotSpec&) override {
        if (label == "Grid")
            for (std::size_t k = 0; k < count; ++k) grid_marks.push_back({x[k], y[k]});
    }
    void plot_finish() override {}
    std::pair<float, float> avail_size() override { return {320.0f, 240.0f}; }
    bool shows(const std::string& line) const { return std::find(texts.begin(), texts.end(), line) != texts.end(); }
    std::string all_texts() const {
        std::string out;
        for (const std::string& s : texts) out += "[" + s + "]";
        return out;
    }
};

std::string read_piece(const char* name) {
    const auto dir = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT) / "examples/mnist/pieces" / name;
    const auto version = std::filesystem::directory_iterator(dir)->path();   // each piece folder holds one version
    std::ifstream in(version / "ui.luau", std::ios::binary);
    REQUIRE_MESSAGE(in.good(), version.string());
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

caliper_ui::UiTensorData tensor(std::vector<std::int64_t> shape, std::vector<double> values) {
    caliper_ui::UiTensorData t;
    t.shape = std::move(shape);
    t.dtype = "f32";
    t.values = std::move(values);
    return t;
}

struct Session {
    nlohmann::json states = nlohmann::json::object();
    std::map<std::string, caliper_ui::UiSeriesData> series{
        {"natural", ::series(0.9)}, {"random", ::series(0.8)}, {"worst", ::series(0.5)}};
};

// One window with the two panels, at its own cursor. The session gives each panel what the window has at that cursor.
struct Window {
    struct Panel {
        caliper_ui::UiVm vm;
        Backend backend;
        caliper_ui::UiFrameInput input;
        std::vector<caliper_ui::UiStateWrite> writes;
    };
    Session& session;
    std::int64_t step;
    std::string run;
    Panel chart, scores;

    Window(Session& s, std::int64_t at) : session(s), step(at) {
        REQUIRE_MESSAGE(chart.vm.load(read_piece("robustness_chart")), chart.vm.diagnostic().message);
        REQUIRE_MESSAGE(scores.vm.load(read_piece("mnist_probe_scores")), scores.vm.diagnostic().message);
        chart.input.panel_id = "robustness_chart";
        scores.input.panel_id = "probe_scores";
        for (int page = 0; page < 8; ++page)
            scores.input.tensors["images_" + std::to_string(page)] = tensor({64, 784}, std::vector<double>(64 * 784, 0.25));
        scores.input.tensors["labels"] = tensor({512}, std::vector<double>(512, 3.0));
    }

    void draw(Panel& panel) {
        panel.input.width = 960.0f;
        panel.input.height = 600.0f;
        panel.input.can_evaluate = false;
        panel.input.run = run;
        panel.input.states = session.states;
        panel.input.cursor.has_history = true;
        panel.input.cursor.live = false;
        panel.input.cursor.step = step;
        panel.input.cursor.latest = 2048;
        panel.backend.texts.clear();
        panel.backend.grid_marks.clear();
        ++panel.input.frame;
        auto out = panel.vm.frame(panel.input, panel.backend);
        REQUIRE_MESSAGE(out.ok(), out.error.message);
        panel.writes = out.state_writes;
        for (const auto& w : out.state_writes) session.states[w.id] = w.value;
    }

    // The chart gets the complete series, and the Scores panel gets the newest value at or before the cursor.
    void frame() {
        chart.input.series = session.series;
        scores.input.bound_sources.clear();
        for (const auto& [slot, s] : session.series) {
            const auto after = std::upper_bound(s.x.begin(), s.x.end(), static_cast<double>(step));
            if (after == s.x.begin()) continue;
            const auto k = static_cast<std::size_t>(after - s.x.begin()) - 1;
            scores.input.tensors[slot] = tensor({}, {s.y[k]});
            scores.input.bound_sources.push_back({slot, slot, caliper::SourceState::ready, static_cast<std::int64_t>(s.x[k])});
        }
        draw(chart);
        draw(scores);
    }

    void check(const std::string& line) { CHECK_MESSAGE(scores.backend.shows(line), scores.backend.all_texts()); }
};

}  // namespace

TEST_CASE("robustness scores: each window shows the accuracies at its own step") {
    Session session;
    Window app(session, 400), page(session, 100);
    app.frame();
    page.frame();
    // The step of the page changes nothing that the app window shows.
    app.draw(app.scores);
    app.check("At step 400");
    app.check("Natural: 92.0%");
    app.check("Random: 82.0%");
    app.check("Worst of 10: 52.0%");
    page.draw(page.scores);
    page.check("At step 100");
    page.check("Natural: 90.5%");
    page.check("Random: 80.5%");
    page.check("Worst of 10: 50.5%");
}

TEST_CASE("robustness scores: the accuracies at the cursor are the last probe-step values at or before it") {
    Session session;
    Window window(session, 101);   // between the probe steps 100 and 102
    window.frame();
    window.check("At step 100");
    window.check("Natural: 90.5%");
    // A correction of the value at the same step shows at once.
    session.series["natural"].y[49] = 0.42;
    window.frame();
    window.check("Natural: 42.0%");
}

TEST_CASE("robustness scores: no accuracy shows before its first step") {
    Session session;
    Window window(session, 1);
    window.frame();
    window.check(u8"At step \u2014");
    window.check(u8"Natural: \u2014");
    window.check(u8"Worst of 10: \u2014");
}

TEST_CASE("robustness chart: no frame writes a state") {
    Session session;
    Window window(session, 100);
    for (const std::int64_t step : {100, 100, 400}) {
        window.step = step;
        window.frame();
        CHECK(window.chart.writes.empty());
    }
}

TEST_CASE("robustness scores: the grid accuracy shows from its step on, and does not change the step of the series") {
    // The grid pass of another window published its value at step 201.
    Session session;
    session.states = {{"sr_grid_step", 201}, {"sr_grid_value", 0.4}};
    Window window(session, 200);
    window.frame();
    window.check(u8"Grid: \u2014");
    for (const std::int64_t step : {201, 400}) {
        window.step = step;
        window.frame();
        window.check("Grid: 40.0% at step 201");
        window.check("At step " + std::to_string(step - step % 2));
    }
    window.step = 200;
    window.frame();
    window.check(u8"Grid: \u2014");
}

TEST_CASE("robustness chart: the chart marks the published grid pass of its own run") {
    Session session;
    session.states = {{"sr_grid_step", 200}, {"sr_grid_value", 0.4}, {"sr_grid_run", "first"}};
    // The chart binds no grid series, thus a series of this name in the script is no source of the mark.
    session.series["grid"] = {{400.0}, {0.35}};
    Window window(session, 100);
    window.run = "first";
    window.frame();
    CHECK(window.chart.backend.grid_marks == std::vector<std::pair<double, double>>{{200.0, 0.4}});
    window.run = "second";
    window.frame();
    CHECK(window.chart.backend.grid_marks.empty());
}
