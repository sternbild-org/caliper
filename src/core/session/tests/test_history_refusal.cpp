#include "core/session/tests/history_refusal_fixture.h"

TEST_CASE("an agent cannot undo or redo, and the person's undo takes back an agent's approved edit") {
    const std::string ws = fresh_dir("history-refusal") + "/workspace";
    write_text(ws + "/data/metrics.csv", "step,loss\n0,1.0\n1,0.5\n");
    auto s = open_session(ws);
    ok(*s, "data.import", {{"paths", {"data/metrics.csv"}}});
    ok(*s, "blueprint.new");
    ok(*s, "source.add", {{"id", "m"}, {"catalog", "table:metrics"}});
    ok(*s, "panel.create", {{"id", "loss"}, {"primitive", "series"}, {"bind", {{"y", "m.loss"}}}});
    // The agent's edit, approved by the person.
    const CommandResult edit =
        invoke(*s, "panel.patch", {{"id", "loss"}, {"patch", {{"title", "From the agent"}}}}, CommandOrigin::agent);
    REQUIRE(edit.error.code == "command.needs_approval");
    REQUIRE(s->registry().approve(edit.approval).ok);
    auto title = [&] { return s->open_blueprint()->blueprint.find_panel("loss")->title; };
    CHECK(title() == std::optional<std::string>("From the agent"));
    const std::size_t lines = read_journal(ws + "/journal/commands.jsonl").events.size();
    for (const char* name : {"history.undo", "history.redo"})
        for (CommandOrigin o : {CommandOrigin::agent, CommandOrigin::mcp}) {
            CAPTURE(name);
            CHECK(err(*s, name, json::object(), o) == "command.not_allowed");
        }
    CHECK(title() == std::optional<std::string>("From the agent"));
    CHECK(read_journal(ws + "/journal/commands.jsonl").events.size() == lines);
    CHECK(s->registry().pending_approvals().empty());
    CHECK(ok(*s, "history.list", json::object(), CommandOrigin::agent)["can_undo"] == true);
    // The person steps back over the agent's edit, and forward again.
    ok(*s, "history.undo");
    CHECK_FALSE(title());
    ok(*s, "history.redo");
    CHECK(title() == std::optional<std::string>("From the agent"));
}
