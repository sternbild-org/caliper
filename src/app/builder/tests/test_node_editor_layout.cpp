// Node Graph Layout Algorithm
#include "support/builder/node_editor_case_fixtures.h"

#include "app/builder/node_editor_layout.h"
#include "app/builder/node_editor_model.h"

#include <core/blueprint/format.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>

using namespace caliper_host;
namespace blueprint = caliper_builder::blueprint;
using caliper_test::node_editor::check_no_overlaps;

TEST_CASE("node_editor: column sort preserves strict weak order on close barycenters") {
    // Construct three connected sources in column 1 with barycenters 101.2 (decl 1),
    // 100.6 (decl 2), and 100.0 (decl 3) using saved predecessor positions in column 0.
    // Default single-pin catalog node height at scale 1.0 is 46 + 22 + 16 = 84 (half = 42).
    const std::string toml = R"toml(
caliper_blueprint = 4
x = { node_editor = { version = 1, pos = { "catalog:table:pc" = [-900.0, 59.2], "catalog:table:pb" = [-700.0, 58.6], "catalog:table:pa" = [-500.0, 58.0] } } }

[[source]]
id = "node_c"
catalog = "table:pc"

[[source]]
id = "node_b"
catalog = "table:pb"

[[source]]
id = "node_a"
catalog = "table:pa"
)toml";

    const auto parsed = blueprint::parse_toml(toml);
    std::string diags;
    for (const auto& d : parsed.diagnostics) diags += d.code + ": " + d.message + " at " + d.path + "\n";
    REQUIRE_MESSAGE(parsed.ok(), diags);

    const NodeGraphModel g = build_node_graph(parsed.blueprint);
    const NodeGraphLayout lay = compute_node_graph_layout(g, parsed.blueprint.x, NodeLayoutMetrics::for_text_scale(1.0f));
    check_no_overlaps(lay, "strict-weak-order-barycenters");

    const NodePlacement* pa = lay.find("source:node_a");
    const NodePlacement* pb = lay.find("source:node_b");
    const NodePlacement* pc = lay.find("source:node_c");
    REQUIRE(pa != nullptr);
    REQUIRE(pb != nullptr);
    REQUIRE(pc != nullptr);
    CHECK(pa->column == pb->column);
    CHECK(pb->column == pc->column);
    // Quantized barycenters: llround(100.0) = 100 (a), llround(100.6) = 101 (b, decl 2),
    // llround(101.2) = 101 (c, decl 1) -> deterministic strict total order a < c < b.
    CHECK(pa->y < pc->y);
    CHECK(pc->y < pb->y);
}

TEST_CASE("node_editor: Sugiyama crossing minimization untangles scrambled multi-pin panel and bipartite graphs") {
    // 1. Multi-pin panel with 5 inputs declared in reverse order relative to alphabetical bind pins
    //    (10 crossings in declaration order -> 0 crossings after port-aware Sugiyama sweeps).
    {
        const std::string toml = R"toml(
caliper_blueprint = 4

[instrument]
title = "Scrambled Multi-Pin Panel"

[[source]]
id = "s_e"
catalog = "live:ce"

[[source]]
id = "s_d"
catalog = "live:cd"

[[source]]
id = "s_c"
catalog = "live:cc"

[[source]]
id = "s_b"
catalog = "live:cb"

[[source]]
id = "s_a"
catalog = "live:ca"

[[panel]]
id = "hub"
primitive = "ui"
title = "Hub"
bind = { a = "s_a", b = "s_b", c = "s_c", d = "s_d", e = "s_e" }
)toml";
        const auto parsed = blueprint::parse_toml(toml);
        REQUIRE(parsed.ok());
        const NodeGraphModel g = build_node_graph(parsed.blueprint);
        const NodeGraphLayout lay = compute_node_graph_layout(g, parsed.blueprint.x);
        check_no_overlaps(lay, "sugiyama-scrambled-multi-pin");
        CHECK(lay.edge_crossings == 0);

        const NodePlacement* sa = lay.find("source:s_a");
        const NodePlacement* sb = lay.find("source:s_b");
        const NodePlacement* sc = lay.find("source:s_c");
        const NodePlacement* sd = lay.find("source:s_d");
        const NodePlacement* se = lay.find("source:s_e");
        REQUIRE(sa != nullptr);
        REQUIRE(sb != nullptr);
        REQUIRE(sc != nullptr);
        REQUIRE(sd != nullptr);
        REQUIRE(se != nullptr);
        CHECK(sa->y < sb->y);
        CHECK(sb->y < sc->y);
        CHECK(sc->y < sd->y);
        CHECK(sd->y < se->y);

        CHECK(lay.find("catalog:live:ca")->y < lay.find("catalog:live:cb")->y);
        CHECK(lay.find("catalog:live:cb")->y < lay.find("catalog:live:cc")->y);
        CHECK(lay.find("catalog:live:cc")->y < lay.find("catalog:live:cd")->y);
        CHECK(lay.find("catalog:live:cd")->y < lay.find("catalog:live:ce")->y);
    }

    // 2. Single-component scrambled multi-panel staircase (s0->p0, s0->p1, s1->p1, s1->p2, s2->p2, s2->p3, s3->p3
    //    with panels declared out of order p3, p1, p0, p2 -> Phase 3 untangles to 0 crossings and orders panels).
    {
        const std::string toml = R"toml(
caliper_blueprint = 4

[instrument]
title = "Scrambled Connected Multi-Panel Staircase"

[[source]]
id = "s0"
catalog = "live:c0"

[[source]]
id = "s1"
catalog = "live:c1"

[[source]]
id = "s2"
catalog = "live:c2"

[[source]]
id = "s3"
catalog = "live:c3"

[[panel]]
id = "p3"
primitive = "series"
bind = { x = "s2", y = "s3" }

[[panel]]
id = "p1"
primitive = "series"
bind = { x = "s0", y = "s1" }

[[panel]]
id = "p0"
primitive = "series"
bind = { y = "s0" }

[[panel]]
id = "p2"
primitive = "series"
bind = { x = "s1", y = "s2" }
)toml";
        const auto parsed = blueprint::parse_toml(toml);
        REQUIRE(parsed.ok());
        const NodeGraphModel g = build_node_graph(parsed.blueprint);
        const NodeGraphLayout lay = compute_node_graph_layout(g, parsed.blueprint.x);
        check_no_overlaps(lay, "sugiyama-scrambled-connected-panels");
        CHECK(lay.edge_crossings == 0);
        const float y0 = lay.find("panel:p0")->y;
        const float y1 = lay.find("panel:p1")->y;
        const float y2 = lay.find("panel:p2")->y;
        const float y3 = lay.find("panel:p3")->y;
        const bool ascending = (y0 < y1 && y1 < y2 && y2 < y3);
        const bool descending = (y0 > y1 && y1 > y2 && y2 > y3);
        CHECK((ascending || descending));

        // Sub-pixel custom row_gap (< 0.333f) respects std::clamp preconditions safely.
        NodeLayoutMetrics tiny_gap = NodeLayoutMetrics::for_text_scale(1.0f);
        tiny_gap.row_gap = 0.2f;
        const NodeGraphLayout lay_tiny = compute_node_graph_layout(g, parsed.blueprint.x, tiny_gap);
        check_no_overlaps(lay_tiny, "sugiyama-subpixel-row-gap");
        CHECK(lay_tiny.edge_crossings == 0);
    }
}

TEST_CASE("node_editor: Sugiyama multi-span edges insert virtual dummy corridors with zero overlap") {
    const std::string toml = R"toml(
caliper_blueprint = 4

[instrument]
title = "Multi-Span Dummy Corridors"

[[state]]
id = "picked"
type = "integer"
default = 0

[[source]]
id = "s_a"
catalog = "live:root"

[[source]]
id = "s_b"
from = "s_a"
  [[source.transform]]
  op = "window"

[[source]]
id = "s_c"
from = "s_b"
  [[source.transform]]
  op = "window"

[[source]]
id = "s_mid"
from = "s_a"
  [[source.transform]]
  op = "slice"
  axis = 0
  index = { state = "picked" }

[[panel]]
id = "scene_view"
primitive = "scene"
bind = { scene = "live:root" }
options = { select = { state = "picked", field = "index" } }
  [[panel.entity]]
  path = "pts"
  draw = "points"
  bind = { positions = "s_c" }

[[panel]]
id = "summary_ui"
primitive = "ui"
bind = { a = "s_a", c = "s_c", mid = "s_mid" }
)toml";

    const auto parsed = blueprint::parse_toml(toml);
    std::string diags;
    for (const auto& d : parsed.diagnostics) diags += d.code + ": " + d.message + "\n";
    REQUIRE_MESSAGE(parsed.ok(), diags);

    const NodeGraphModel g = build_node_graph(parsed.blueprint);
    const NodeGraphLayout lay = compute_node_graph_layout(g, parsed.blueprint.x);
    check_no_overlaps(lay, "sugiyama-multi-span-dummies");

    // Direct catalog:live:root -> panel:scene_view and s_a -> panel:summary_ui span 3+ ranks.
    CHECK(lay.dummy_nodes >= 3);
    CHECK(lay.find("catalog:live:root")->column < lay.find("source:s_a")->column);
    CHECK(lay.find("source:s_a")->column < lay.find("source:s_b")->column);
    CHECK(lay.find("source:s_b")->column < lay.find("source:s_c")->column);
    CHECK(lay.find("source:s_c")->column < lay.find("panel:scene_view")->column);
    // Semantic feedback edge panel:scene_view.pick -> state:picked.write keeps state left of panel.
    CHECK(lay.find("state:picked")->column < lay.find("panel:scene_view")->column);
}

TEST_CASE("node_editor: Brandes-Kopf aligns connected pins horizontally across tall and compact nodes") {
    const std::string toml = R"toml(
caliper_blueprint = 4

[instrument]
title = "Brandes-Kopf Pin Alignment"

[[piece]]
name = "tall_producer"
version = 1
description = "Publishes seven buffers so r6 sits at output pin index 6"
[[piece.resources]]
id = "r0"
kind = "buffer"
element = "vec4<f32>"
count = 8
publish = true
[[piece.resources]]
id = "r1"
kind = "buffer"
element = "vec4<f32>"
count = 8
publish = true
[[piece.resources]]
id = "r2"
kind = "buffer"
element = "vec4<f32>"
count = 8
publish = true
[[piece.resources]]
id = "r3"
kind = "buffer"
element = "vec4<f32>"
count = 8
publish = true
[[piece.resources]]
id = "r4"
kind = "buffer"
element = "vec4<f32>"
count = 8
publish = true
[[piece.resources]]
id = "r5"
kind = "buffer"
element = "vec4<f32>"
count = 8
publish = true
[[piece.resources]]
id = "r6"
kind = "buffer"
element = "vec4<f32>"
count = 8
publish = true
[piece.derive]
passes = [{ entry = "run", workgroups = [1, 1, 1], writes = ["r0", "r1", "r2", "r3", "r4", "r5", "r6"] }]

[[piece]]
name = "compact_consumer"
version = 1
description = "Single-input UI consumer"
[[piece.inputs]]
name = "mesh"
kind = "buffer"
element = "vec4<f32>"
[piece.ui]
frame_ms = 4.0

[[program]]
id = "tall"
piece = { name = "tall_producer", version = 1, from = "inline", hash = "sha256:0000000000000000000000000000000000000000000000000000000000000000" }

[[program]]
id = "compact"
piece = { name = "compact_consumer", version = 1, from = "inline", hash = "sha256:0000000000000000000000000000000000000000000000000000000000000000" }
bind = { mesh = "program:tall/r6" }
panel = "view"

[[panel]]
id = "view"
primitive = "ui"
title = "Compact Output"
)toml";

    const auto parsed = blueprint::parse_toml(toml);
    std::string diags;
    for (const auto& d : parsed.diagnostics) diags += d.code + ": " + d.message + "\n";
    REQUIRE_MESSAGE(parsed.ok(), diags);

    const NodeLayoutMetrics m = NodeLayoutMetrics::for_text_scale(1.0f);
    const NodeGraphModel g = build_node_graph(parsed.blueprint);
    const NodeGraphLayout lay = compute_node_graph_layout(g, parsed.blueprint.x, m);
    check_no_overlaps(lay, "brandes-kopf-pin-alignment");

    const GraphNode* n_tall = g.find_node("program:tall");
    const GraphNode* n_compact = g.find_node("program:compact");
    const GraphNode* n_view = g.find_node("panel:view");
    const NodePlacement* p_tall = lay.find("program:tall");
    const NodePlacement* p_compact = lay.find("program:compact");
    const NodePlacement* p_view = lay.find("panel:view");
    REQUIRE(n_tall != nullptr);
    REQUIRE(n_compact != nullptr);
    REQUIRE(n_view != nullptr);
    REQUIRE(p_tall != nullptr);
    REQUIRE(p_compact != nullptr);
    REQUIRE(p_view != nullptr);

    auto pin_off = [&](const GraphNode& node, const NodePlacement& pl, std::string_view port, PinDirection dir) {
        const auto& pins = (dir == PinDirection::input) ? node.inputs : node.outputs;
        for (size_t k = 0; k < pins.size(); ++k) {
            if (pins[k].port == port) {
                return std::clamp(m.header_height + (static_cast<float>(k) + 0.5f) * m.pin_row_height, 0.0f,
                                  pl.height);
            }
        }
        FAIL("missing pin " << port);
        return 0.0f;
    };

    const float tall_out_off = pin_off(*n_tall, *p_tall, "r6", PinDirection::output);
    const float compact_in_off = pin_off(*n_compact, *p_compact, "mesh", PinDirection::input);
    const float compact_out_off = pin_off(*n_compact, *p_compact, "ui", PinDirection::output);
    const float view_in_off = pin_off(*n_view, *p_view, "program", PinDirection::input);

    // Naive margin_y top-stacking would leave a >= 132 px vertical pin mismatch.
    const float naive_delta = std::fabs(tall_out_off - compact_in_off);
    REQUIRE(naive_delta > 100.0f);

    const float aligned_delta = std::fabs((p_tall->y + tall_out_off) - (p_compact->y + compact_in_off));
    const float panel_delta = std::fabs((p_compact->y + compact_out_off) - (p_view->y + view_in_off));
    CHECK(aligned_delta < 2.0f);
    CHECK(panel_delta < 2.0f);
    CHECK(p_compact->y > m.margin_y + 80.0f);
    CHECK(p_view->y > m.margin_y + 80.0f);
}
