// Node Editor Projection, Layout, and Framing
#include "support/builder/node_editor_case_fixtures.h"

#include "app/builder/builder_items.h"
#include "app/builder/builder_pane.h"
#include "app/builder/node_editor_draw.h"
#include "app/builder/node_editor_layout.h"
#include "app/builder/node_editor_model.h"
#include "runtime/blueprint_runtime/blueprint_layout.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"

#include <core/blueprint/format.h>
#include <doctest/doctest.h>
#include <imgui.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace caliper_host;
namespace blueprint = caliper_builder::blueprint;
using nlohmann::json;
using caliper_test::node_editor::HeadlessImGui;
using caliper_test::node_editor::ReadOnlyMemoryPort;
using caliper_test::node_editor::check_no_overlaps;
using caliper_test::node_editor::check_unique_imnodes_ids;
using caliper_test::node_editor::fixture_path;
using caliper_test::node_editor::mnist_path;
using caliper_test::node_editor::parse_file;

TEST_CASE("node_editor: graph projection and layout on all five MNIST blueprints") {
    // 1. Class Separation
    {
        const auto bp = parse_file(mnist_path("class_separation"));
        const NodeGraphModel g = build_node_graph(bp);
        check_unique_imnodes_ids(g);
        CHECK(g.count_category(NodeCategory::catalog) == 5);
        CHECK(g.count_category(NodeCategory::source) == 11);
        CHECK(g.count_category(NodeCategory::state) == 5);  // 4 declared + state:cursor
        CHECK(g.count_category(NodeCategory::control) == 2);
        CHECK(g.count_category(NodeCategory::piece) == 2);
        CHECK(g.count_category(NodeCategory::panel) == 2);
        CHECK(g.find_node("state:cursor") != nullptr);
        CHECK(g.find_node("state:show_trail") != nullptr);
        CHECK(g.has_edge("catalog:live:probe.class_separation.logits", "out", "source:probe_logits", "in"));
        CHECK(g.has_edge("source:probe_logits", "out", "source:digit_trajectory", "in"));
        CHECK(g.has_edge("state:selected_digit", "value", "source:digit_trajectory", "step[1].index"));
        CHECK(g.has_edge("control:step_transport", "write", "state:cursor", "write"));
        CHECK(g.has_edge("program:class_axes_ui", "ui", "panel:class_projection", "program"));
        CHECK(g.has_edge("source:digit_trajectory", "out", "panel:class_projection", "trajectory"));
        CHECK(g.has_edge("source:loss_history", "out", "panel:digit_inspector", "loss"));
        CHECK(g.has_edge("source:selected_labels", "out", "panel:digit_inspector", "selected_labels"));

        const NodeGraphLayout lay = compute_node_graph_layout(g, bp.x);
        check_no_overlaps(lay, "class_separation");
        // Verify left-to-right column progression on key chain.
        CHECK(lay.find("catalog:live:probe.class_separation.logits")->column < lay.find("source:probe_logits")->column);
        CHECK(lay.find("source:probe_logits")->column < lay.find("source:digit_trajectory")->column);
        CHECK(lay.find("source:digit_trajectory")->column < lay.find("panel:class_projection")->column);
    }

    // 2. Decision Boundary
    {
        const auto bp = parse_file(mnist_path("decision_boundary"));
        const NodeGraphModel g = build_node_graph(bp);
        check_unique_imnodes_ids(g);
        CHECK(g.count_category(NodeCategory::program) == 2);
        CHECK(g.count_category(NodeCategory::piece) == 2);
        CHECK(g.count_category(NodeCategory::panel) == 2);
        CHECK(g.count_edges(EdgeKind::live_bridge) == 2);
        CHECK(g.count_edges(EdgeKind::program_input) == 4);
        CHECK(g.find_node("catalog:live:program.probe_digit_bank") == nullptr);
        CHECK(g.find_node("catalog:live:program.probe_digit_meta") == nullptr);
        CHECK(g.has_edge("catalog:live:probe.images", "out", "program:probe_digit_bank", "images"));
        CHECK(g.has_edge("program:probe_digit_bank", "out", "source:digit_bank", "in"));
        CHECK(g.has_edge("program:probe_digit_meta", "out", "source:digit_meta", "in"));
        CHECK(g.has_edge("source:digit_meta", "out", "source:retained_digit_meta", "in"));
        CHECK(g.has_edge("program:morph_stage_ui", "ui", "panel:morph_stage", "program"));

        const NodeGraphLayout lay = compute_node_graph_layout(g, bp.x);
        check_no_overlaps(lay, "decision_boundary");
        CHECK(lay.find("catalog:live:probe.images")->column < lay.find("program:probe_digit_bank")->column);
        CHECK(lay.find("program:probe_digit_bank")->column < lay.find("source:digit_bank")->column);
        CHECK(lay.find("source:digit_bank")->column < lay.find("panel:morph_stage")->column);
    }

    // 3. Digit Occlusion
    {
        const auto bp = parse_file(mnist_path("digit_occlusion"));
        const NodeGraphModel g = build_node_graph(bp);
        check_unique_imnodes_ids(g);
        CHECK(g.count_category(NodeCategory::program) == 9);
        CHECK(g.count_category(NodeCategory::piece) == 2);
        CHECK(g.count_category(NodeCategory::panel) == 2);
        CHECK(g.count_category(NodeCategory::state) == 32);
        CHECK(g.count_edges(EdgeKind::live_bridge) == 9);
        CHECK(g.find_node("catalog:live:program.probe_images_0") == nullptr);

        const NodeGraphLayout lay = compute_node_graph_layout(g, bp.x);
        check_no_overlaps(lay, "digit_occlusion");
    }

    // 4. Spatial Robustness
    {
        const auto bp = parse_file(mnist_path("spatial_robustness"));
        const NodeGraphModel g = build_node_graph(bp);
        check_unique_imnodes_ids(g);
        CHECK(g.count_category(NodeCategory::program) == 10);
        CHECK(g.count_category(NodeCategory::piece) == 3);
        CHECK(g.count_category(NodeCategory::panel) == 3);
        CHECK(g.count_category(NodeCategory::control) == 2);
        CHECK(g.count_category(NodeCategory::state) == 41);  // 40 declared + state:cursor
        CHECK(g.count_edges(EdgeKind::live_bridge) == 10);
        CHECK(g.count_edges(EdgeKind::source_chain) == 3);
        CHECK(g.has_edge("program:robust_draws", "out", "source:robust_draws", "in"));
        CHECK(g.has_edge("control:step_transport", "write", "state:cursor", "write"));

        const NodeGraphLayout lay = compute_node_graph_layout(g, bp.x);
        check_no_overlaps(lay, "spatial_robustness");
    }

    // 5. Stroke Evidence
    {
        const auto bp = parse_file(mnist_path("stroke_evidence"));
        const NodeGraphModel g = build_node_graph(bp);
        check_unique_imnodes_ids(g);
        CHECK(g.count_category(NodeCategory::catalog) == 12);
        CHECK(g.count_category(NodeCategory::source) == 12);
        CHECK(g.count_category(NodeCategory::state) == 10);
        CHECK(g.count_category(NodeCategory::piece) == 5);
        CHECK(g.count_category(NodeCategory::panel) == 5);
        CHECK(g.count_edges(EdgeKind::program_panel) == 5);
        CHECK(g.has_edge("catalog:live:eval.single.occlusion", "out", "source:eval_reply", "in"));
        CHECK(g.has_edge("source:eval_reply", "out", "panel:evidence", "eval_reply"));
        CHECK(g.has_edge("catalog:live:eval.reply.evidence", "out", "source:eval_reply_legacy", "in"));
        CHECK(g.has_edge("source:eval_reply_legacy", "out", "panel:evidence", "eval_reply_legacy"));

        const NodeGraphLayout lay = compute_node_graph_layout(g, bp.x);
        check_no_overlaps(lay, "stroke_evidence");
    }
}

TEST_CASE("node_editor: graph projection on v4 fixtures") {
    // every-primitive.blueprint.toml
    {
        const auto bp = parse_file(fixture_path("every-primitive.blueprint.toml"));
        const NodeGraphModel g = build_node_graph(bp);
        check_unique_imnodes_ids(g);
        CHECK(g.count_category(NodeCategory::panel) == 9);
        const GraphNode* sql_src = g.find_node("source:q");
        REQUIRE(sql_src != nullptr);
        CHECK(sql_src->find_pin("in", PinDirection::input) == nullptr);
        CHECK_FALSE(sql_src->notes.empty());
        CHECK(g.has_edge("source:acts", "out", "source:probs", "in"));
        CHECK(g.has_edge("source:metrics", ".step", "panel:p2", "x"));
        CHECK(g.has_edge("source:metrics", ".value", "panel:last", "value"));
        check_no_overlaps(compute_node_graph_layout(g, bp.x), "every-primitive");
    }

    // programs.blueprint.toml
    {
        const auto bp = parse_file(fixture_path("programs.blueprint.toml"));
        const NodeGraphModel g = build_node_graph(bp);
        check_unique_imnodes_ids(g);
        CHECK(g.count_category(NodeCategory::program) == 2);
        CHECK(g.count_category(NodeCategory::panel) == 1);
        CHECK(g.has_edge("catalog:live:layers.0.weight", "out", "program:rows", "w"));
        CHECK(g.has_edge("program:rows", "geometry", "panel:world", "program"));
        CHECK(g.has_edge("catalog:live:model", "out", "panel:world", "scene"));
        CHECK(g.find_node("program:image")->find_pin("out", PinDirection::output) != nullptr);
        check_no_overlaps(compute_node_graph_layout(g, bp.x), "programs");
    }

    // piece-interface.blueprint.toml
    {
        const auto bp = parse_file(fixture_path("piece-interface.blueprint.toml"));
        const NodeGraphModel g = build_node_graph(bp);
        check_unique_imnodes_ids(g);
        const GraphNode* piece_node = g.find_node("program:gain_ui");
        REQUIRE(piece_node != nullptr);
        CHECK(piece_node->category == NodeCategory::piece);
        CHECK(piece_node->find_pin("param:scale", PinDirection::input) != nullptr);
        CHECK(g.has_edge("program:gain_ui", "ui", "panel:inspector", "program"));
        CHECK(g.has_edge("source:metrics", ".loss", "panel:inspector", "loss"));
        check_no_overlaps(compute_node_graph_layout(g, bp.x), "ui-piece");
    }

    // dashboard.blueprint.toml
    {
        const auto bp = parse_file(fixture_path("dashboard.blueprint.toml"));
        const NodeGraphModel g = build_node_graph(bp);
        check_unique_imnodes_ids(g);
        CHECK(g.count_category(NodeCategory::catalog) == 2);
        CHECK(g.count_category(NodeCategory::source) == 2);
        CHECK(g.count_category(NodeCategory::panel) == 3);
        const GraphNode* metrics = g.find_node("source:metrics");
        REQUIRE(metrics != nullptr);
        CHECK(metrics->find_pin(".step", PinDirection::output) != nullptr);
        CHECK(metrics->find_pin(".loss", PinDirection::output) != nullptr);
        CHECK(metrics->find_pin(".accuracy", PinDirection::output) != nullptr);
        CHECK(g.has_edge("source:metrics", ".loss", "panel:curves", "y"));
        CHECK(g.has_edge("source:metrics", ".accuracy", "panel:curves", "y"));
        CHECK(g.has_edge("source:attn", "out", "panel:attention", "values"));
        check_no_overlaps(compute_node_graph_layout(g, bp.x), "dashboard");
    }
}

TEST_CASE("node_editor: all eight edge mechanisms, scene entities, and x.node_editor overrides") {
    const std::string toml = R"toml(
caliper_blueprint = 4
x = { node_editor = { version = 1, pos = { "source:raw" = [412.5, 88.0], "panel:scene3d" = [1250.0, 210.0], "bad_entry" = ["nope", 1] } } }

[instrument]
title = "All Mechanisms"

[[source]]
id = "raw"
catalog = "tensor:features"

[[source]]
id = "derived"
from = "raw"
  [[source.transform]]
  op = "slice"
  axis = 0
  index = { state = "picked_idx" }

[[source]]
id = "bridged"
catalog = "live:program.compute_pass"

[[state]]
id = "picked_idx"
type = "integer"
default = 0
min = 0.0
max = 100.0

[[state]]
id = "hi_bound"
type = "number"
default = 10.0

[[control]]
id = "idx_slider"
kind = "slider"
bind = "state:picked_idx"
options = { min = 0.0, max = { state = "hi_bound" } }

[[control]]
id = "gain_ctrl"
kind = "slider"
bind = "value"
options = { min = 0.0, max = 4.0, value = 1.0 }

[[program]]
id = "compute_pass"
inputs = [{ var = "x", source = "live:weights" }]
output = { kind = "tensor", shape = [16, 16] }
params = { gain = { control = "gain_ctrl" } }
wgsl = "@compute @workgroup_size(1) fn main() {}"

[[piece]]
name = "producer_piece"
version = 1
description = "Publishes buffer"
[[piece.resources]]
id = "verts"
kind = "buffer"
element = "vec4<f32>"
count = 64
publish = true
[piece.derive]
passes = [{ entry = "run", workgroups = [1, 1, 1], writes = ["verts"] }]

[[piece]]
name = "consumer_piece"
version = 1
description = "Reads published buffer and draws"
[[piece.inputs]]
name = "mesh"
kind = "buffer"
element = "vec4<f32>"
[piece.draw]
passes = [{ kind = "render", fragment = "fs" }]

[[program]]
id = "prod_inst"
piece = { name = "producer_piece", version = 1, from = "inline", hash = "sha256:0000000000000000000000000000000000000000000000000000000000000000" }

[[program]]
id = "cons_inst"
piece = { name = "consumer_piece", version = 1, from = "inline", hash = "sha256:0000000000000000000000000000000000000000000000000000000000000000" }
bind = { mesh = "program:prod_inst/verts" }
panel = "scene3d"

[[panel]]
id = "scene3d"
primitive = "scene"
bind = { scene = "live:world" }
options = { select = { state = "picked_idx", field = "index" } }
  [[panel.entity]]
  path = "cloud"
  draw = "points"
  bind = { positions = "derived", values = "bridged" }
  options = { highlight = { selection = "scene3d", field = "index" } }

[[panel]]
id = "summary"
primitive = "text"
options = { format = "idx={idx}", fields = { idx = { state = "picked_idx" } } }
  [[panel.annotation]]
  id = "thresh"
  kind = "threshold"
  axis = "y"
  value = { control = "gain_ctrl" }
)toml";

    const auto parsed = blueprint::parse_toml(toml);
    std::string diags;
    for (const auto& d : parsed.diagnostics) diags += d.code + ": " + d.message + " at " + d.path + "\n";
    REQUIRE_MESSAGE(parsed.ok(), diags);

    const NodeGraphModel g = build_node_graph(parsed.blueprint);
    check_unique_imnodes_ids(g);

    // Every single one of the 8 edge mechanisms must be represented.
    CHECK(g.count_edges(EdgeKind::catalog_origin) >= 1);
    CHECK(g.count_edges(EdgeKind::source_chain) >= 1);
    CHECK(g.count_edges(EdgeKind::program_input) >= 2);  // live tensor + piece resource chain
    CHECK(g.count_edges(EdgeKind::live_bridge) >= 1);
    CHECK(g.count_edges(EdgeKind::program_panel) >= 1);
    CHECK(g.count_edges(EdgeKind::panel_bind) >= 4);     // live:world, entity slots, entity->panel
    CHECK(g.count_edges(EdgeKind::state_write) >= 2);    // slider->state and panel.pick->state
    CHECK(g.count_edges(EdgeKind::reference) >= 6);      // transform, slider max, param, entity highlight, text, ann

    CHECK(g.has_edge("program:prod_inst", "verts", "program:cons_inst", "mesh"));
    CHECK(g.has_edge("program:cons_inst", "draw", "panel:scene3d", "program"));
    CHECK(g.has_edge("entity:scene3d/cloud", "scene", "panel:scene3d", "entities"));
    CHECK(g.has_edge("panel:scene3d", "pick", "state:picked_idx", "write"));
    CHECK(g.has_edge("panel:scene3d", "pick", "entity:scene3d/cloud", "ref:highlight"));
    CHECK(g.has_edge("state:hi_bound", "value", "control:idx_slider", "ref:max"));
    CHECK(g.has_edge("control:gain_ctrl", "value", "program:compute_pass", "param:gain"));
    CHECK(g.has_edge("control:gain_ctrl", "value", "panel:summary", "ref:ann.thresh.value"));

    // Verify x.node_editor saved coordinate overrides are honored verbatim.
    const NodeGraphLayout lay = compute_node_graph_layout(g, parsed.blueprint.x);
    const NodePlacement* p_raw = lay.find("source:raw");
    const NodePlacement* p_scene = lay.find("panel:scene3d");
    const NodePlacement* p_derived = lay.find("source:derived");
    REQUIRE(p_raw != nullptr);
    REQUIRE(p_scene != nullptr);
    REQUIRE(p_derived != nullptr);
    CHECK(p_raw->from_saved);
    CHECK(p_raw->x == doctest::Approx(412.5f));
    CHECK(p_raw->y == doctest::Approx(88.0f));
    CHECK(p_scene->from_saved);
    CHECK(p_scene->x == doctest::Approx(1250.0f));
    CHECK(p_scene->y == doctest::Approx(210.0f));
    CHECK_FALSE(p_derived->from_saved);
    check_no_overlaps(lay, "all-mechanisms-saved-pos");
}

TEST_CASE("node_editor: rejects overflowing saved positions, sanitizes NaN scale, and handles source cycles") {
    // 1. Overflowing saved coordinates (1e100) and out-of-range coordinates (> 1e6).
    {
        const std::string toml = R"toml(
caliper_blueprint = 4
[[source]]
id = "s1"
catalog = "table:t1"
[[source]]
id = "s2"
from = "s1"
[[source]]
id = "s3"
from = "s2"
)toml";
        const auto parsed = blueprint::parse_toml(toml);
        REQUIRE(parsed.ok());

        const NodeGraphModel g = build_node_graph(parsed.blueprint);
        const json bp_x = {
            {"node_editor",
             {{"pos",
               {{"source:s1", {1e100, 10.0}},
                {"source:s2", {10.0, -1e100}},
                {"source:s3", {2.0e6, 20.0}},
                {"catalog:table:t1", {50.0, 60.0}}}}}}};

        const NodeGraphLayout lay = compute_node_graph_layout(g, bp_x);
        check_no_overlaps(lay, "overflow-saved-pos");
        CHECK(std::isfinite(lay.min_x));
        CHECK(std::isfinite(lay.min_y));
        CHECK(std::isfinite(lay.max_x));
        CHECK(std::isfinite(lay.max_y));
        CHECK_FALSE(lay.find("source:s1")->from_saved);
        CHECK_FALSE(lay.find("source:s2")->from_saved);
        CHECK_FALSE(lay.find("source:s3")->from_saved);
        CHECK(lay.find("catalog:table:t1")->from_saved);
        CHECK(lay.find("catalog:table:t1")->x == doctest::Approx(50.0f));
        CHECK(lay.find("catalog:table:t1")->y == doctest::Approx(60.0f));
    }

    // 2. NaN and infinite text_scale in NodeLayoutMetrics and headless draw.
    {
        const float nan_scale = std::numeric_limits<float>::quiet_NaN();
        const float inf_scale = std::numeric_limits<float>::infinity();
        const NodeLayoutMetrics m_def = NodeLayoutMetrics::for_text_scale(1.0f);
        const NodeLayoutMetrics m_nan = NodeLayoutMetrics::for_text_scale(nan_scale);
        const NodeLayoutMetrics m_inf = NodeLayoutMetrics::for_text_scale(inf_scale);
        const NodeLayoutMetrics m_ninf = NodeLayoutMetrics::for_text_scale(-inf_scale);
        CHECK(m_nan.node_width == doctest::Approx(m_def.node_width));
        CHECK(m_nan.column_gap == doctest::Approx(m_def.column_gap));
        CHECK(m_inf.node_width == doctest::Approx(m_def.node_width));
        CHECK(m_ninf.node_width == doctest::Approx(m_def.node_width));

        const std::string toml = R"toml(
caliper_blueprint = 4
[[panel]]
id = "p1"
primitive = "text"
options = { text = "Hello" }
)toml";
        const auto parsed = blueprint::parse_toml(toml);
        REQUIRE(parsed.ok());

        HeadlessImGui ui(800.0f, 600.0f);
        BlueprintLook nan_look = ui.look;
        nan_look.text_scale = nan_scale;
        NodeEditorState state;
        BuilderItems items;
        NodeEditorCallbacks callbacks;

        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(800.0f, 600.0f));
        ImGui::Begin("##nan_scale_test", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
        const NodeEditorBarResult bar = draw_node_editor_mode_bar({0.0f, 0.0f, 800.0f, 600.0f}, nan_look, true, 1, 0,
                                                                  items);
        CHECK(std::isfinite(bar.body.x));
        CHECK(std::isfinite(bar.body.y));
        CHECK(std::isfinite(bar.body.w));
        CHECK(std::isfinite(bar.body.h));
        draw_node_editor_graph(state, &parsed.blueprint, blueprint::to_toml(parsed.blueprint), nullptr, 0, bar.body,
                               nan_look, "", "", callbacks, items);
        ImGui::End();
        ImGui::Render();

        const auto* node = items.find("graph:node:panel:p1");
        REQUIRE(node);
        CHECK(std::isfinite(node->x));
        CHECK(std::isfinite(node->y));
        CHECK(std::isfinite(node->w));
        CHECK(std::isfinite(node->h));
        CHECK(node->w > 40.0f);
    }

    // 3. Cyclic source graph (A -> B -> A).
    {
        const std::string toml = R"toml(
caliper_blueprint = 4
[[source]]
id = "a"
from = "b"
[[source]]
id = "b"
from = "a"
[[panel]]
id = "view"
primitive = "series"
bind = { x = "a", y = "b" }
)toml";
        const auto parsed = blueprint::parse_toml(toml);
        REQUIRE(parsed.ok());

        const NodeGraphModel g = build_node_graph(parsed.blueprint);
        check_unique_imnodes_ids(g);
        CHECK(g.has_edge("source:b", "out", "source:a", "in"));
        CHECK(g.has_edge("source:a", "out", "source:b", "in"));
        CHECK(g.has_edge("source:a", "out", "panel:view", "x"));
        CHECK(g.has_edge("source:b", "out", "panel:view", "y"));

        const NodeGraphLayout lay = compute_node_graph_layout(g, parsed.blueprint.x);
        check_no_overlaps(lay, "cyclic-sources");
        CHECK(std::isfinite(lay.min_x));
        CHECK(std::isfinite(lay.max_x));
    }
}

TEST_CASE("node_editor: pieces_revision re-projects async workspace pieces and set_graph_mode resets divider drag") {
    // 1. Async piece.list update re-projects workspace piece outputs via pieces_revision_.
    {
        const std::string toml = R"toml(
caliper_blueprint = 4
[[program]]
id = "ws_node"
piece = { name = "late_piece", version = 1, from = "workspace", hash = "sha256:0000000000000000000000000000000000000000000000000000000000000000" }
[[panel]]
id = "p_left"
primitive = "text"
options = { text = "Left" }
[[panel]]
id = "p_right"
primitive = "text"
options = { text = "Right" }
[layout]
split = "horizontal"
ratio = 0.5
children = ["p_left", "p_right"]
)toml";
        const auto parsed = blueprint::parse_toml(toml);
        REQUIRE(parsed.ok());

        auto port = std::make_unique<ReadOnlyMemoryPort>(parsed.blueprint, "async_ws");
        auto* raw = port.get();
        BuilderPane::Options opts;
        opts.node_editor = true;
        BuilderPane pane(std::move(port), opts);
        pane.set_build_mode(true);
        pane.set_graph_mode(true);

        HeadlessImGui ui(1280.0f, 800.0f);
        ui.draw_frame(pane);
        BlueprintRect pin_rect;
        CHECK_FALSE(pane.item_rect("graph:pin:program:ws_node:late_out", &pin_rect));

        // Deliver piece.list result after Frame 1.
        raw->set_piece_list({{"pieces",
                              {{{"name", "late_piece"},
                                {"version", 1},
                                {"from", "workspace"},
                                {"draws", false},
                                {"outputs", {"late_out"}}}}}});
        ui.draw_frame(pane);
        ui.draw_frame(pane);
        REQUIRE(pane.item_rect("graph:pin:program:ws_node:late_out", &pin_rect));
        CHECK(pin_rect.w > 0.0f);

        // 2. Switching to graph mode cancels an active canvas divider drag cleanly.
        pane.set_graph_mode(false);
        ui.draw_frame(pane);
        BlueprintRect div_rect;
        REQUIRE(pane.item_rect("divider:", &div_rect));

        ImGuiIO& io = ImGui::GetIO();
        const float dx = div_rect.x + div_rect.w * 0.5f;
        const float dy = div_rect.y + div_rect.h * 0.5f;
        io.AddMousePosEvent(dx, dy);
        ui.draw_frame(pane);
        io.AddMouseButtonEvent(0, true);
        ui.draw_frame(pane);
        CHECK(pane.in_gesture());

        // Enter graph mode mid-drag (mouse still down).
        pane.set_graph_mode(true);
        CHECK_FALSE(pane.in_gesture());
        ui.draw_frame(pane);

        // Return to canvas mode while still moving mouse: drag must NOT resume.
        pane.set_graph_mode(false);
        io.AddMousePosEvent(dx + 80.0f, dy);
        ui.draw_frame(pane);
        io.AddMouseButtonEvent(0, false);
        ui.draw_frame(pane);
        CHECK(pane.sent().empty());
        CHECK(raw->mutating_calls == 0);
    }
}

TEST_CASE("node_editor: Sugiyama determinism, non-overlap across full corpus, and Class Separation 1600x1100 framing") {
    struct Entry {
        std::string name;
        std::string path;
    };
    const std::vector<Entry> corpus = {
        {"mnist_class_separation", mnist_path("class_separation")},
        {"mnist_decision_boundary", mnist_path("decision_boundary")},
        {"mnist_digit_occlusion", mnist_path("digit_occlusion")},
        {"mnist_spatial_robustness", mnist_path("spatial_robustness")},
        {"mnist_stroke_evidence", mnist_path("stroke_evidence")},
        {"fixture_attention_entropy", fixture_path("attention-entropy.blueprint.toml")},
        {"fixture_dashboard", fixture_path("dashboard.blueprint.toml")},
        {"fixture_every_primitive", fixture_path("every-primitive.blueprint.toml")},
        {"fixture_instruments", fixture_path("instruments.blueprint.toml")},
        {"fixture_minimal", fixture_path("minimal.blueprint.toml")},
        {"fixture_programs", fixture_path("programs.blueprint.toml")},
        {"fixture_ui_piece", fixture_path("piece-interface.blueprint.toml")},
    };

    for (const auto& entry : corpus) {
        CAPTURE(entry.name);
        const blueprint::Blueprint bp = parse_file(entry.path);
        const NodeGraphModel g = build_node_graph(bp);
        const NodeGraphLayout lay1 = compute_node_graph_layout(g, bp.x);
        const NodeGraphLayout lay2 = compute_node_graph_layout(g, bp.x);

        check_no_overlaps(lay1, entry.name);
        CHECK(lay1.columns == lay2.columns);
        CHECK(lay1.dummy_nodes == lay2.dummy_nodes);
        CHECK(lay1.edge_crossings == lay2.edge_crossings);
        CHECK(lay1.min_x == lay2.min_x);
        CHECK(lay1.min_y == lay2.min_y);
        CHECK(lay1.max_x == lay2.max_x);
        CHECK(lay1.max_y == lay2.max_y);
        REQUIRE(lay1.placements.size() == lay2.placements.size());
        for (size_t i = 0; i < lay1.placements.size(); ++i) {
            CHECK(lay1.placements[i].x == lay2.placements[i].x);
            CHECK(lay1.placements[i].y == lay2.placements[i].y);
            CHECK(lay1.placements[i].column == lay2.placements[i].column);
        }
        if (!g.nodes.empty()) {
            CHECK(std::isfinite(lay1.min_x));
            CHECK(std::isfinite(lay1.min_y));
            CHECK(std::isfinite(lay1.max_x));
            CHECK(std::isfinite(lay1.max_y));
            CHECK(lay1.max_x > lay1.min_x);
            CHECK(lay1.max_y > lay1.min_y);
        }
    }

    // Class Separation with added live_curve panel must stay compact inside 1600x1100 without panning.
    {
        blueprint::Blueprint bp = parse_file(mnist_path("class_separation"));
        blueprint::Panel live_curve;
        live_curve.id = "live_curve";
        live_curve.primitive = blueprint::Primitive::series;
        live_curve.title = "Live Training Curve";
        blueprint::SlotValue y_bind;
        y_bind.bindings = {"loss_history"};
        live_curve.bind["y"] = std::move(y_bind);
        bp.panels.push_back(std::move(live_curve));

        const NodeLayoutMetrics m = NodeLayoutMetrics::for_text_scale(1.0f);
        const NodeGraphModel g = build_node_graph(bp);
        const NodeGraphLayout lay = compute_node_graph_layout(g, bp.x, m);
        check_no_overlaps(lay, "class_separation_plus_live_curve");
        CHECK(lay.min_y == doctest::Approx(m.margin_y));

        auto port = std::make_unique<ReadOnlyMemoryPort>(bp, "class_sep_live_curve");
        BuilderPane::Options opts;
        opts.node_editor = true;
        BuilderPane pane(std::move(port), opts);
        pane.set_build_mode(true);
        pane.set_graph_mode(true);

        HeadlessImGui ui(1600.0f, 1100.0f);
        ui.draw_frame(pane);
        ui.draw_frame(pane);

        BlueprintRect canvas;
        REQUIRE(pane.item_rect("graph:canvas", &canvas));
        auto check_visible = [&](const char* item_key) {
            BlueprintRect r;
            const std::string key_str(item_key);
            REQUIRE(pane.item_rect(item_key, &r));
            INFO("item: " << key_str << " rect=[" << r.x << "," << r.y << ".." << r.right() << "," << r.bottom()
                          << "] canvas=[" << canvas.x << "," << canvas.y << ".." << canvas.right() << ","
                          << canvas.bottom() << "]");
            CAPTURE(key_str);
            CAPTURE(r.x);
            CAPTURE(r.y);
            CAPTURE(r.right());
            CAPTURE(r.bottom());
            CAPTURE(canvas.x);
            CAPTURE(canvas.y);
            CAPTURE(canvas.right());
            CAPTURE(canvas.bottom());
            CHECK(r.x >= canvas.x);
            CHECK(r.y >= canvas.y);
            CHECK(r.right() <= canvas.right());
            CHECK(r.bottom() <= canvas.bottom());
        };
        check_visible("graph:node:catalog:live:loss");
        check_visible("graph:pin:source:accuracy_history:out");
        check_visible("graph:pin:panel:live_curve:y");
        check_visible("graph:node:state:selected_digit");
    }
}
