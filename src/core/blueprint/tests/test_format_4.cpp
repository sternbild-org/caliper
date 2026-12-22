// The reader of blueprint format 4: the conversion of a format 4 tree into a format 5 tree
// (format_4.h, docs/development/blueprint-format-4.md, Conversion to Format 5).
#include <string>

#include <doctest/doctest.h>

#include "core/blueprint/format_4.h"

namespace cs = caliper_builder::blueprint;
using nlohmann::json;

namespace {

json format_4_document() {
    return json::parse(R"({
        "caliper_blueprint": 4,
        "panel": [
            {"id": "loss", "primitive": "series", "bind": {"y": "loss"}},
            {"id": "world", "primitive": "scene", "bind": {"scene": "world"},
             "options": {"view_camera": {"target": [0, 0, 0], "distance": 4, "azimuth": 30, "elevation": 20},
                         "views": [{"name": "top", "target": [0, 0, 0], "distance": 6, "azimuth": 0, "elevation": 90}],
                         "up": "+z"},
             "entity": [{"path": "points", "draw": "points", "bind": "cloud"},
                        {"path": "curve", "draw": "lines", "bind": "path"}]}
        ],
        "stage": [{"kind": "fragment", "panel": "world", "entity": "points"}],
        "provenance": {"foreign": true, "reviewed": [
            {"target": "stage:glow", "sha256": "aa"},
            {"target": "program:heat", "sha256": "bb"}]}
    })");
}

}  // namespace

TEST_CASE("a format 4 document converts to format 5 with the panel kind, the cameras and the entity parts") {
    json doc = format_4_document();
    const cs::Format4Conversion c = cs::convert_from_format_4(doc);
    CHECK(doc["caliper_blueprint"] == cs::kFormatVersion);
    CHECK(doc["panel"][0] == json::parse(R"({"id": "loss", "kind": "series", "bind": {"y": "loss"}})"));
    const json& world = doc["panel"][1];
    CHECK(world["kind"] == "scene");
    CHECK_FALSE(world.contains("primitive"));
    CHECK(world["options"]["camera"]["distance"] == 4);
    CHECK(world["options"]["cameras"][0]["name"] == "top");
    CHECK(world["options"]["up"] == "+z");
    CHECK_FALSE(world["options"].contains("view_camera"));
    CHECK_FALSE(world["options"].contains("views"));
    CHECK(world["entity"][0]["part"] == "points");
    CHECK(world["entity"][1]["part"] == "lines");
    CHECK_FALSE(world["entity"][0].contains("draw"));
    CHECK(c.moved.size() == 6);
}

TEST_CASE("a format 4 stage leaves the document with blueprint.stage_replaced, and its review hash goes too") {
    json doc = format_4_document();
    const cs::Format4Conversion c = cs::convert_from_format_4(doc);
    CHECK_FALSE(doc.contains("stage"));
    REQUIRE(c.diagnostics.size() == 1);
    CHECK(c.diagnostics[0].code == "blueprint.stage_replaced");
    CHECK(c.diagnostics[0].severity == cs::Severity::warning);
    CHECK(c.diagnostics[0].path == "stage[0]");
    CHECK(doc["provenance"]["reviewed"] == json::parse(R"([{"target": "program:heat", "sha256": "bb"}])"));
}

TEST_CASE("the conversion of a format 4 document gives the same tree each time") {
    json a = format_4_document();
    json b = format_4_document();
    cs::convert_from_format_4(a);
    cs::convert_from_format_4(b);
    CHECK(a.dump() == b.dump());
}

TEST_CASE("a format 4 key stays when the document already holds its format 5 name") {
    json doc = json::parse(R"({"caliper_blueprint": 4, "panel": [{"id": "a", "primitive": "series", "kind": "text"}]})");
    const cs::Format4Conversion c = cs::convert_from_format_4(doc);
    CHECK(doc["panel"][0]["primitive"] == "series");
    CHECK(doc["panel"][0]["kind"] == "text");
    CHECK(c.moved.empty());
}

TEST_CASE("the positions of renamed format 4 keys move to their format 5 paths") {
    json doc = format_4_document();
    const cs::Format4Conversion c = cs::convert_from_format_4(doc);
    cs::SourceMap positions{{"panel[1].primitive", {3, 1}},
                            {"panel[1].options.views", {6, 1}},
                            {"panel[1].options.views[0].name", {6, 12}},
                            {"panel[1].options.viewsx", {7, 1}},
                            {"panel[1].entity[1].draw", {9, 1}}};
    cs::move_positions(positions, c.moved);
    CHECK(positions.at("panel[1].kind").line == 3);
    CHECK(positions.at("panel[1].options.cameras").line == 6);
    CHECK(positions.at("panel[1].options.cameras[0].name").column == 12);
    CHECK(positions.at("panel[1].options.viewsx").line == 7);
    CHECK(positions.at("panel[1].entity[1].part").line == 9);
    CHECK_FALSE(positions.count("panel[1].primitive"));
}

TEST_CASE("a format 4 panel argument and entity argument of a saved session state convert alone") {
    json panel = json::parse(R"({"id": "w", "primitive": "scene", "options": {"views": []}, "entity": [{"draw": "points"}]})");
    cs::convert_panel_from_format_4(panel);
    CHECK(panel == json::parse(R"({"id": "w", "kind": "scene", "options": {"cameras": []}, "entity": [{"part": "points"}]})"));
    json entity = json::parse(R"({"path": "e", "draw": "surface"})");
    cs::convert_entity_from_format_4(entity);
    CHECK(entity == json::parse(R"({"path": "e", "part": "surface"})"));
    json text = "not a table";
    cs::convert_panel_from_format_4(text);
    CHECK(text == "not a table");
}
