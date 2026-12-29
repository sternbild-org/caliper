// Checks that scene picks preserve source rows and steps after path transforms.
#include "runtime/blueprint_runtime/blueprint_entities.h"
#include "runtime/blueprint_runtime/tests/exemplar_test_support.h"

#include "support/builder/panel.h"

#include <doctest/doctest.h>

using namespace blueprint_test;
using nlohmann::json;

TEST_CASE("Point and line picks keep the input row of a sampled path") {
    const auto dir = fresh_dir("path-rows");
    write_safetensors_f32(dir + "/track.safetensors", "xyz", {4, 3},
                          {10, 11, 12, 20, 21, 22, 30, 31, 32, 40, 41, 42});
    auto opened = caliper_builder::Session::open(caliper_ui::luau_checks(), dir + "/workspace");
    REQUIRE_MESSAGE(opened.error.ok(), opened.error.message);
    auto& session = *opened.session;
    ok(session, "data.import", {{"paths", {dir + "/track.safetensors"}}, {"run", true}});
    ok(session, "blueprint.new");
    ok(session, "source.add", {{"id", "track"}, {"catalog", "tensor:track_xyz"}});
    // Four rows with room for two vertices keep rows 0 and 2.
    ok(session, "source.add", {{"id", "route"}, {"from", "track"},
                               {"transform", {{{"op", "path"}, {"max_points", 2}}}}});
    ok(session, "source.add", {{"id", "sample"}, {"catalog", "live:sample"}, {"history", 2}});
    ok(session, "source.add", {{"id", "trail"}, {"from", "sample"},
                               {"transform", {{{"op", "window"}, {"steps", 2}}, {{"op", "path"}}}}});
    ok(session, "panel.create", caliper_test::panel_args("world", "scene", {{"scene", "live:model"}}));
    const auto add = [&](const char* path, const char* draw, const json& bind) {
        ok(session, "entity.set", {{"panel", "world"}, {"entity", {{"path", path}, {"draw", draw}, {"bind", bind}}}});
    };
    add("dots", "points", "route");
    add("line", "lines", {{"positions", "route.positions"}});
    add("raw", "points", {{"positions", "track"}});

    add("steps", "points", "trail");
    add("stamps", "lines", {{"positions", "trail.positions"}});

    const auto open = session.open_blueprint();
    REQUIRE(open);
    const auto* panel = open->blueprint.find_panel("world");
    REQUIRE(panel);
    auto live = std::make_shared<exemplar_test::SyntheticMnistLiveSource>();
    session.data_sources().set(caliper_builder::CatalogKind::live, live);
    session.history().configure(open->blueprint);
    for (int step : {11, 23}) {
        auto item = caliper_builder::TensorData::allocate(caliper_builder::DType::f32, {3});
        REQUIRE(item.error.ok());
        const float xyz[] = {float(step), 0, 0};
        std::memcpy(item.tensor.mutable_data(), xyz, sizeof(xyz));
        live->set_tensor("live:sample", item.tensor);
        session.history().append("live:sample", step, item.tensor);
    }
    caliper_host::BlueprintScene scene;
    scene.set_entities(*panel, session.resolve("world"), &open->blueprint);
    for (const std::string path : {"dots", "line", "raw", "steps", "stamps"}) {
        INFO(path);
        const auto pick = scene.pick_fields("blueprint/" + path, 1);
        REQUIRE(pick);
        const auto fields = ok(session, "selection.set", {{"panel", "world"}, {"entity", path}, {"index", 1}}).at("fields");
        const bool window = path == "steps" || path == "stamps";
        const bool sampled = path == "dots" || path == "line";
        REQUIRE(pick->position);
        CHECK((*pick->position)[0] == (window ? 23 : sampled ? 30 : 20));
        CHECK(fields.at("x") == (*pick->position)[0]);
        CHECK(pick->index == 1);
        CHECK(fields.at("index") == 1);
        if (window) CHECK(pick->step == 23);
        if (sampled) {
            CHECK(pick->row_id == 2);
            CHECK(fields.value("row_id", json()) == 2);
        } else {
            CHECK_FALSE(pick->row_id);
            CHECK_FALSE(fields.contains("row_id"));
        }
    }
}
