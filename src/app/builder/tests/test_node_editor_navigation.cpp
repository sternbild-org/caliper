// Node Editor Modes, Capture, and Focus
#include "support/builder/node_editor_case_fixtures.h"

#include "app/builder/builder_pane.h"
#include "app/builder/node_editor_model.h"
#include "app/pages/page_capture.h"
#include "protocol/env_gen.h"
#include "runtime/blueprint_runtime/blueprint_layout.h"
#include "runtime/ui/control_press.h"

#include <core/blueprint/format.h>
#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <utility>

using namespace caliper_host;
namespace blueprint = caliper_builder::blueprint;
using caliper_test::node_editor::HeadlessImGui;
using caliper_test::node_editor::ReadOnlyMemoryPort;
using caliper_test::node_editor::mnist_path;
using caliper_test::node_editor::parse_file;

namespace {

void press_mode(HeadlessImGui& ui, BuilderPane& pane, const char* name) {
    caliper_ui::ControlPress press;
    press.offer(name);
    ui.draw_frame(pane);
    REQUIRE_MESSAGE(press.finish(), name);
}

struct ScopedEnvVar {
    std::string name;
    std::optional<std::string> prev;

    explicit ScopedEnvVar(std::string n, std::optional<std::string> val) : name(std::move(n)) {
        if (const char* cur = std::getenv(name.c_str())) prev = std::string(cur);
        if (val) setenv(name.c_str(), val->c_str(), 1);
        else unsetenv(name.c_str());
    }
    ~ScopedEnvVar() {
        if (prev) setenv(name.c_str(), prev->c_str(), 1);
        else unsetenv(name.c_str());
    }
};

}  // namespace

TEST_CASE("node_editor: Graph is available in Build mode by default") {
    ScopedEnvVar unset_gate(caliper_env::kNodeEditor, std::nullopt);
    const blueprint::Blueprint bp = parse_file(mnist_path("class_separation"));
    BuilderPane pane(std::make_unique<ReadOnlyMemoryPort>(bp));
    HeadlessImGui ui;
    BlueprintRect button, graph_canvas;

    CHECK(pane.node_editor_enabled());
    CHECK_FALSE(pane.build_mode());
    CHECK_FALSE(pane.graph_mode());
    ui.draw_frame(pane);
    CHECK_FALSE(pane.item_rect("bar:graph", &button));

    pane.set_build_mode(true);
    ui.draw_frame(pane);
    CHECK_FALSE(pane.graph_mode());
    CHECK_FALSE(pane.item_rect("graph:canvas", &graph_canvas));
    CHECK(pane.item_rect("bar:canvas", &button));
    REQUIRE(pane.item_rect("bar:graph", &button));

    press_mode(ui, pane, "bar:graph");
    CHECK(pane.graph_mode());
    CHECK(pane.item_rect("graph:canvas", &graph_canvas));
    CHECK(pane.sent().empty());
}

TEST_CASE("node_editor: a page capture has the graph and not the rest of Build") {
    ScopedEnvVar unset_gate(caliper_env::kNodeEditor, std::nullopt);
    BuilderPane pane(std::make_unique<ReadOnlyMemoryPort>(parse_file(mnist_path("class_separation"))));
    pane.set_build_mode(true);
    pane.set_graph_mode(true);
    HeadlessImGui ui;
    ui.draw_frame(pane);
    PageCapture capture;
    ui.draw_frame(pane, false, &capture);
    BlueprintRect r;
    REQUIRE(pane.item_rect("graph:canvas", &r));
    // The edge of a shape can pass the canvas by one pixel.
    const ImRect canvas(r.x - 1, r.y - 1, r.right() + 1, r.bottom() + 1);
    int graph = 0, rest = 0;
    for (const auto* list : capture.compose(*ImGui::GetDrawData())->CmdLists)
        for (const auto& cmd : list->CmdBuffer) {
            const bool clipped = canvas.Contains(ImRect(cmd.ClipRect));
            for (unsigned i = cmd.IdxOffset; i < cmd.IdxOffset + cmd.ElemCount; ++i)
                ++(clipped || canvas.Contains(list->VtxBuffer[cmd.VtxOffset + list->IdxBuffer[i]].pos) ? graph : rest);
        }
    CHECK(graph > 0);
    CHECK(rest == 0);
}

TEST_CASE("node_editor: explicit CALIPER_NODE_EDITOR gate and option precedence") {
    const blueprint::Blueprint bp = parse_file(mnist_path("class_separation"));

    {
        ScopedEnvVar off_gate(caliper_env::kNodeEditor, "0");
        auto port = std::make_unique<ReadOnlyMemoryPort>(bp);
        auto* raw = port.get();
        BuilderPane pane(std::move(port));
        pane.set_build_mode(true);

        CHECK_FALSE(pane.node_editor_enabled());
        CHECK_FALSE(pane.graph_mode());
        pane.set_graph_mode(true);
        CHECK_FALSE(pane.graph_mode());

        HeadlessImGui ui;
        ui.draw_frame(pane);
        BlueprintRect r;
        CHECK_FALSE(pane.item_rect("bar:graph", &r));
        CHECK_FALSE(pane.item_rect("bar:canvas", &r));
        CHECK_FALSE(pane.item_rect("graph:canvas", &r));

        CHECK(pane.sent().empty());
        CHECK(raw->mutating_calls == 0);
    }

    {
        ScopedEnvVar off_gate(caliper_env::kNodeEditor, "0");
        BuilderPane::Options opts;
        opts.node_editor = true;
        BuilderPane pane(std::make_unique<ReadOnlyMemoryPort>(bp), opts);
        CHECK(pane.node_editor_enabled());
    }

    {
        ScopedEnvVar on_gate(caliper_env::kNodeEditor, "1");
        BuilderPane pane(std::make_unique<ReadOnlyMemoryPort>(bp));
        CHECK(pane.node_editor_enabled());
        pane.set_graph_mode(true);
        CHECK(pane.graph_mode());

        BuilderPane::Options opts;
        opts.node_editor = false;
        BuilderPane disabled_pane(std::make_unique<ReadOnlyMemoryPort>(bp), opts);
        CHECK_FALSE(disabled_pane.node_editor_enabled());
    }
}

TEST_CASE("node_editor: Canvas and Graph buttons switch the editor") {
    const blueprint::Blueprint bp = parse_file(mnist_path("class_separation"));
    BuilderPane::Options opts;
    opts.node_editor = true;
    BuilderPane pane(std::make_unique<ReadOnlyMemoryPort>(bp), opts);
    pane.set_build_mode(true);

    CHECK(pane.node_editor_enabled());
    CHECK_FALSE(pane.graph_mode());

    HeadlessImGui ui;
    ui.draw_frame(pane);
    BlueprintRect canvas_btn, graph_btn;
    REQUIRE(pane.item_rect("bar:canvas", &canvas_btn));
    REQUIRE(pane.item_rect("bar:graph", &graph_btn));
    // At the default scale, mode_button_width adds 9 pixels on each side of the label.
    CHECK(canvas_btn.w > 10.0f);
    CHECK(graph_btn.w > 10.0f);

    press_mode(ui, pane, "bar:graph");
    CHECK(pane.graph_mode());
    REQUIRE(pane.item_rect("bar:canvas", &canvas_btn));
    press_mode(ui, pane, "bar:canvas");
    CHECK_FALSE(pane.graph_mode());
    CHECK(pane.sent().empty());
}

TEST_CASE("node_editor: headless ImGui render, item_rect registration, and click-to-focus sync") {
    // Class Separation headless render + click sync.
    {
        const auto bp = parse_file(mnist_path("class_separation"));
        auto port = std::make_unique<ReadOnlyMemoryPort>(bp, "class_separation");
        auto* raw = port.get();
        BuilderPane::Options opts;
        opts.node_editor = true;
        BuilderPane pane(std::move(port), opts);
        pane.set_build_mode(true);
        pane.set_graph_mode(true);
        REQUIRE(pane.graph_mode());

        HeadlessImGui ui(1600.0f, 960.0f);
        ui.draw_frame(pane);
        ui.draw_frame(pane);

        BlueprintRect bar_graph, bar_canvas, reset_btn, graph_canvas;
        REQUIRE(pane.item_rect("bar:graph", &bar_graph));
        REQUIRE(pane.item_rect("bar:canvas", &bar_canvas));
        REQUIRE(pane.item_rect("graph:reset_view", &reset_btn));
        REQUIRE(pane.item_rect("graph:canvas", &graph_canvas));
        CHECK(bar_graph.w > 0.0f);
        CHECK(bar_canvas.w > 0.0f);
        CHECK(reset_btn.w > 0.0f);
        CHECK(graph_canvas.w > 400.0f);
        CHECK(graph_canvas.h > 400.0f);

        const NodeGraphModel g = build_node_graph(bp);
        for (const auto& node : g.nodes) {
            BlueprintRect nr;
            INFO("node: " << node.key);
            REQUIRE(pane.item_rect("graph:node:" + node.key, &nr));
            CHECK(nr.w > 40.0f);
            CHECK(nr.h > 20.0f);
            for (const auto& pin : node.inputs) {
                BlueprintRect pr;
                INFO("in pin: " << node.key << ":" << pin.port);
                REQUIRE(pane.item_rect("graph:pin:" + node.key + ":" + pin.port, &pr));
                CHECK(pr.w > 0.0f);
                CHECK(pr.h > 0.0f);
            }
            for (const auto& pin : node.outputs) {
                BlueprintRect pr;
                INFO("out pin: " << node.key << ":" << pin.port);
                REQUIRE(pane.item_rect("graph:pin:" + node.key + ":" + pin.port, &pr));
                CHECK(pr.w > 0.0f);
                CHECK(pr.h > 0.0f);
            }
        }

        // Clicking a panel node focuses it in BuilderPane (Properties inspects it).
        BlueprintRect panel_rect;
        REQUIRE(pane.item_rect("graph:node:panel:class_projection", &panel_rect));
        ui.click_point(pane, panel_rect.x + panel_rect.w * 0.5f, panel_rect.y + 12.0f);
        CHECK(pane.focused_panel() == "class_projection");
        CHECK(pane.selected_graph_node() == "panel:class_projection");

        // Clicking a source node focuses it in BuilderPane (Properties inspects it).
        BlueprintRect source_rect;
        REQUIRE(pane.item_rect("graph:node:source:probe_logits", &source_rect));
        ui.click_point(pane, source_rect.x + source_rect.w * 0.5f, source_rect.y + 12.0f);
        CHECK(pane.focused_source() == "blueprint:probe_logits");
        CHECK(pane.focused_panel().empty());
        CHECK(pane.selected_graph_node() == "source:probe_logits");

        // Clicking a control node selects it in the graph without emitting mutations.
        BlueprintRect ctrl_rect;
        REQUIRE(pane.item_rect("graph:node:control:step_transport", &ctrl_rect));
        ui.click_point(pane, ctrl_rect.x + ctrl_rect.w * 0.5f, ctrl_rect.y + 12.0f);
        CHECK(pane.selected_graph_node() == "control:step_transport");

        // Strictly read-only: zero commands sent, document stays clean.
        CHECK(pane.sent().empty());
        CHECK(raw->mutating_calls == 0);
        REQUIRE(pane.open_blueprint().has_value());
        CHECK_FALSE(pane.open_blueprint()->dirty);
    }

    // Spatial Robustness (~80 nodes) headless render check.
    {
        const auto bp = parse_file(mnist_path("spatial_robustness"));
        auto port = std::make_unique<ReadOnlyMemoryPort>(bp, "spatial_robustness");
        BuilderPane::Options opts;
        opts.node_editor = true;
        BuilderPane pane(std::move(port), opts);
        pane.set_build_mode(true);
        pane.set_graph_mode(true);

        HeadlessImGui ui(1600.0f, 960.0f);
        ui.draw_frame(pane);
        ui.draw_frame(pane);

        const NodeGraphModel g = build_node_graph(bp);
        for (const auto& node : g.nodes) {
            BlueprintRect nr;
            REQUIRE(pane.item_rect("graph:node:" + node.key, &nr));
            CHECK(nr.w > 40.0f);
            CHECK(nr.h > 20.0f);
        }
        CHECK(pane.sent().empty());
    }
}

TEST_CASE("node_editor: blueprint switch clears selection, preserves external focus sync, and reuses slots cleanly") {
    const std::string toml_a = R"toml(
caliper_blueprint = 4
[instrument]
title = "Blueprint A"
[[panel]]
id = "a1"
primitive = "text"
options = { text = "A1" }
[[panel]]
id = "a2"
primitive = "text"
options = { text = "A2" }
)toml";

    const std::string toml_b = R"toml(
caliper_blueprint = 4
[instrument]
title = "Blueprint B"
[[panel]]
id = "b1"
primitive = "text"
options = { text = "B1" }
[[panel]]
id = "b2"
primitive = "text"
options = { text = "B2" }
)toml";

    const std::string toml_c = R"toml(
caliper_blueprint = 4
[instrument]
title = "Blueprint C"
[[panel]]
id = "c1"
primitive = "text"
options = { text = "C1" }
[[panel]]
id = "c2"
primitive = "text"
options = { text = "C2" }
)toml";

    const auto pa = blueprint::parse_toml(toml_a);
    const auto pb = blueprint::parse_toml(toml_b);
    const auto pc = blueprint::parse_toml(toml_c);
    REQUIRE(pa.ok());
    REQUIRE(pb.ok());
    REQUIRE(pc.ok());

    auto port = std::make_unique<ReadOnlyMemoryPort>(pa.blueprint, "bp_a");
    auto* raw = port.get();
    BuilderPane::Options opts;
    opts.node_editor = true;
    BuilderPane pane(std::move(port), opts);
    pane.set_build_mode(true);
    pane.set_graph_mode(true);

    HeadlessImGui ui(1280.0f, 800.0f);
    ui.draw_frame(pane);
    ui.draw_frame(pane);

    // Select panel:a1 in Blueprint A.
    BlueprintRect a1_rect;
    REQUIRE(pane.item_rect("graph:node:panel:a1", &a1_rect));
    ui.click_point(pane, a1_rect.x + a1_rect.w * 0.5f, a1_rect.y + 12.0f);
    CHECK(pane.focused_panel() == "a1");
    CHECK(pane.selected_graph_node() == "panel:a1");

    // Switch to Blueprint B: selection must clear cleanly with no INT_MIN leak.
    raw->set_blueprint(pb.blueprint, "bp_b");
    ui.draw_frame(pane);
    ui.draw_frame(pane);
    CHECK(pane.focused_panel().empty());
    CHECK(pane.selected_graph_node().empty());

    // External focus sync must still select panel:b2 on Blueprint B.
    pane.focus_panel("b2");
    ui.draw_frame(pane);
    CHECK(pane.selected_graph_node() == "panel:b2");

    // Clear focus, then switch to Blueprint C whose nodes reuse freed pool slots from A.
    pane.clear_focus();
    ui.draw_frame(pane);
    CHECK(pane.selected_graph_node().empty());

    raw->set_blueprint(pc.blueprint, "bp_c");
    ui.draw_frame(pane);
    ui.draw_frame(pane);
    CHECK(pane.focused_panel().empty());
    CHECK(pane.selected_graph_node().empty());

    // Clicking a node in Blueprint C still syncs focus cleanly.
    BlueprintRect c1_rect;
    REQUIRE(pane.item_rect("graph:node:panel:c1", &c1_rect));
    ui.click_point(pane, c1_rect.x + c1_rect.w * 0.5f, c1_rect.y + 12.0f);
    CHECK(pane.focused_panel() == "c1");
    CHECK(pane.selected_graph_node() == "panel:c1");
    CHECK(pane.sent().empty());
    CHECK(raw->mutating_calls == 0);
}
