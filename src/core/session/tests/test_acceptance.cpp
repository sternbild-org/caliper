// Checks dashboard data and layout after history edits, a save, a reopen and journal replay.
#include "core/session/tests/acceptance_fixture.h"

TEST_CASE("acceptance in process: import, build the dashboard, undo, resolve, save, reopen and replay") {
    const std::string root = fresh_dir("acceptance");
    const std::string ws = root + "/workspace";
    const std::string outside = root + "/outside";
    write_data(outside);
    const blueprint::Blueprint dashboard = parse_fixture("dashboard.blueprint.toml");

    json summaries;
    {
        auto s = open_session(ws);
        const json imported = ok(*s, "data.import",
                                 {{"paths", {outside + "/run42_metrics.parquet", outside + "/attn.safetensors"}}, {"run", false}});
        REQUIRE(imported["refused"].empty());
        REQUIRE(imported["loaders"].size() == 2);
        CHECK(imported["loaders"][0]["reader"] == "parquet");
        CHECK(imported["loaders"][1]["reader"] == "safetensors");
        for (const auto& l : imported["loaders"]) ok(*s, "loader.run", {{"id", l["id"]}});
        const json listed = ok(*s, "catalog.list");
        REQUIRE(listed["entries"].size() == 2);
        CHECK(listed["entries"][0]["id"] == "table:run42_metrics");
        CHECK(listed["entries"][1]["id"] == "tensor:attn_weights");
        CHECK(listed["entries"][1]["shape"] == json{2, 3, 4, 4});

        for (const auto& command : build_commands(dashboard)) {
            const std::string& name = command.first;
            const json& args = command.second;
            CAPTURE(name);
            const json r = ok(*s, name, args);
            if (r.contains("diff")) CHECK(!r["diff"].get<std::string>().empty());
        }
        CHECK(s->open_blueprint()->blueprint == dashboard);
        CHECK(s->open_blueprint()->text == blueprint::to_toml(dashboard));

        // Undo the layout and the last panel, redo one, then the other.
        const json undone = ok(*s, "history.undo", {{"steps", 2}});
        CHECK(undone["steps"][0]["label"] == "layout.set");
        CHECK(undone["steps"][1]["label"] == "panel.create");
        CHECK(s->open_blueprint()->blueprint.panels.size() == 2);
        CHECK(ok(*s, "history.list")["redo"].size() == 2);
        ok(*s, "history.redo");
        CHECK(s->open_blueprint()->blueprint.panels.size() == 3);
        CHECK(s->open_blueprint()->blueprint.layout != dashboard.layout);
        ok(*s, "history.redo");
        CHECK(s->open_blueprint()->blueprint == dashboard);
        CHECK(err(*s, "history.redo") == "history.nothing_to_redo");

        summaries = check_dashboard_data([&](const std::string& id) { return s->resolve(id); });

        const json saved = ok(*s, "instrument.save", {{"id", "run42-dashboard"}});
        CHECK(saved["blueprint"] == "instruments/run42-dashboard/run42-dashboard.blueprint.toml");
        const std::string manifest = read_text(ws + "/" + saved["manifest"].get<std::string>());
        CHECK(manifest.find("kind = \"blueprint\"") != std::string::npos);
        CHECK(manifest.find("blueprint = \"run42-dashboard.blueprint.toml\"") != std::string::npos);
        CHECK(manifest.find("id = \"local.run42-dashboard\"") != std::string::npos);
        CHECK(s->open_blueprint()->dirty == false);
        s->close();
    }

    // A new session over the same workspace finds the instrument and its data.
    {
        auto s = open_session(ws);
        REQUIRE(s->open_blueprint());
        CHECK(s->open_blueprint()->blueprint == dashboard);
        CHECK(ok(*s, "instrument.list")["instruments"][0]["id"] == "run42-dashboard");
        const json opened = ok(*s, "instrument.open", {{"id", "run42-dashboard"}});
        CHECK(opened["title"] == "Run 42");
        CHECK(s->open_blueprint()->blueprint == dashboard);
        CHECK(s->open_blueprint()->dirty == false);
        const json again = check_dashboard_data([&](const std::string& id) { return s->resolve(id); });
        CHECK(again == summaries);
    }

    // The journal replays to the same blueprint.
    const BlueprintReplay replay = replay_blueprint_journal(caliper_test::format_checks, ws);
    REQUIRE_MESSAGE(replay.error.ok(), replay.error.code << ": " << replay.error.message);
    REQUIRE(replay.blueprint);
    CHECK(*replay.blueprint == dashboard);
    CHECK(replay.problems.empty());
}
