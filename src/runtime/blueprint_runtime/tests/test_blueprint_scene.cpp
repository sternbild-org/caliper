// Scene events identify the selected panel and entity. A local scene view
// applies the wire camera and entity filters on the frame thread.
#include "protocol/env_gen.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/live/live_views_scene.h"   // scene_path_matches

#include <core/session/events.h>
#include <core/blueprint/format.h>

#include <doctest/doctest.h>

#include <fstream>
#include <sstream>

using namespace caliper_host;
namespace blueprint = caliper_builder::blueprint;
using nlohmann::json;

TEST_CASE("scene panel: a pick becomes a pick event with the panel id and the scene as its view") {
    caliper_builder::Event ev;
    const std::string detail =
        R"({"entity": "modules", "primitive": "boxes", "index": 2, "row_id": 2, "position": [0.0, 2.0, 0.0]})";
    REQUIRE(blueprint_scene_event("pick", "world", "model", detail, {}, &ev));
    CHECK(ev.kind == caliper_builder::EventKind::pick);
    CHECK(ev.panel == "world");
    CHECK(ev.view == "model");
    CHECK(ev.origin == "ui");
    CHECK(ev.fields == json::parse(detail));
}

TEST_CASE("scene panel: a selection, and a cleared selection, become select events") {
    caliper_builder::Event ev;
    const std::string detail =
        R"({"entities": [{"entity": "modules", "primitive": "boxes", "indices": [0, 1], "row_ids": [0, 1]}], "truncated": false})";
    REQUIRE(blueprint_scene_event("select", "world", "model", detail, {}, &ev));
    CHECK(ev.kind == caliper_builder::EventKind::select);
    CHECK(ev.fields.at("entities").size() == 1);
    REQUIRE(blueprint_scene_event("select", "world", "model", "{}", {}, &ev));
    CHECK(ev.fields == json{{"entities", json::array()}, {"truncated", false}});
    CHECK_FALSE(blueprint_scene_event("pick", "world", "model", "not json", {}, &ev));
    CHECK_FALSE(blueprint_scene_event("pick", "world", "model", "[1, 2]", {}, &ev));
}

TEST_CASE("scene panel: a pick and a selection give the entity of a program its path in the blueprint") {
    const std::map<std::string, std::string> paths = {{"shapes/near-0123456789ab", "shapes/near"}};
    caliper_builder::Event ev;
    REQUIRE(blueprint_scene_event("pick", "world", "model", R"({"entity": "shapes/near-0123456789ab", "index": 2})", paths, &ev));
    CHECK(ev.fields == json{{"entity", "shapes/near"}, {"index", 2}});
    REQUIRE(blueprint_scene_event("select", "world", "model",
        R"({"entities": [{"entity": "mesh"}, {"entity": "shapes/near-0123456789ab"}], "truncated": false})", paths, &ev));
    CHECK(ev.fields.at("entities") == json{{{"entity", "mesh"}}, {{"entity", "shapes/near"}}});
}

TEST_CASE("scene panel: the test seam asks for a pick only in a scene panel of the blueprint") {
    std::ifstream in(std::string(CALIPER_BLUEPRINT_FIXTURES) + "/instruments.blueprint.toml", std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    auto parsed = blueprint::parse_toml(ss.str());
    REQUIRE(parsed.ok());
    BlueprintTextures textures;
    BlueprintRuntime runtime(textures);
    CHECK_FALSE(runtime.pick_scene("world", 0.5f, 0.5f));   // no blueprint yet
    runtime.set_blueprint(parsed.blueprint);
    CHECK(runtime.pick_scene("world", 0.5f, 0.5f));
    CHECK_FALSE(runtime.pick_scene("lr", 0.5f, 0.5f));      // a control
    CHECK_FALSE(runtime.pick_scene("nothing", 0.5f, 0.5f));
}

TEST_CASE("scene panel: include and exclude patterns match a path by segments, with * for one and ** for any") {
    using caliper_live_views::scene_path_matches;
    CHECK(scene_path_matches("blocks/3", "blocks/3"));
    CHECK_FALSE(scene_path_matches("blocks/3", "blocks/30"));
    CHECK(scene_path_matches("blocks/*", "blocks/3"));
    CHECK_FALSE(scene_path_matches("blocks/*", "blocks/3/attn"));
    CHECK_FALSE(scene_path_matches("blocks/*", "blocks"));
    CHECK(scene_path_matches("blocks/**", "blocks"));
    CHECK(scene_path_matches("blocks/**", "blocks/3/attn/heads"));
    CHECK(scene_path_matches("**/heads", "blocks/3/attn/heads"));
    CHECK(scene_path_matches("*/3/**", "blocks/3/attn"));
    CHECK(scene_path_matches("**", "anything/at/all"));
    // An empty pattern or path, and a pattern or path past 16 segments, match nothing.
    CHECK_FALSE(scene_path_matches("", "blocks"));
    CHECK_FALSE(scene_path_matches("blocks", ""));
    std::string deep = "a";
    for (int i = 0; i < 16; ++i) deep += "/a";
    CHECK_FALSE(scene_path_matches("**", deep));
    CHECK_FALSE(scene_path_matches(deep, "a"));
}

// ---- The scene view's starting camera and its fit as the scene arrives ---------------------------
// (design/scenes.md, Starting Camera; design/instrument-interface.md, Starting Camera and Saved
// Views). A scene view on the offscreen canvas's device takes the scene's parts as wire messages.

#include "runtime/blueprint_runtime/blueprint_offscreen.h"
