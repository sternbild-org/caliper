#include "core/session/tests/review_fixture.h"

#include <functional>

TEST_CASE("an agent's blueprint edit waits for the person's review with its diff, and the person decides") {
    Fixture f("review-decide");
    CHECK(f.s->review().agent);
    CHECK(f.s->review().mcp);
    CHECK_FALSE(f.s->review().ui);
    CHECK_FALSE(f.s->review().api);
    // The person's own edits, the builder's and a program's run at once.
    ok(*f.s, "panel.patch", f.title_patch("By hand"), kUi);
    ok(*f.s, "panel.patch", f.title_patch("By builder"), CommandOrigin::builder);
    ok(*f.s, "panel.patch", f.title_patch("By program"), kApi);
    CHECK(f.title() == std::optional<std::string>("By program"));

    // An agent's edit is parked with its review; nothing changes yet.
    const std::string before = f.text();
    const std::size_t lines = f.lines();
    const std::size_t steps = f.steps();
    const CommandResult parked = invoke(*f.s, "panel.patch", f.title_patch("From the agent"), kAgent, "turn-1");
    REQUIRE(parked.error.code == "command.needs_approval");
    CHECK_FALSE(parked.approval.empty());
    const auto pending = f.s->registry().pending_approvals();
    REQUIRE(pending.size() == 1);
    CHECK(pending[0].approval == parked.approval);
    CHECK(pending[0].invocation.group == "turn-1");
    const json review = pending[0].review;
    REQUIRE(review.is_object());
    const std::string diff = review["diff"].get<std::string>();
    CHECK(diff.rfind("--- a/blueprint.toml\n+++ b/blueprint.toml\n", 0) == 0);
    CHECK(diff.find("-title = \"By program\"") != std::string::npos);
    CHECK(diff.find("+title = \"From the agent\"") != std::string::npos);
    CHECK(review["warnings"].is_array());
    bool saw_continuous_warning = false;
    for (const auto& w : review["warnings"]) {
        if (w.value("code", "") == "blueprint.lint_no_continuous_link") {
            saw_continuous_warning = true;
            CHECK(w.value("message", "").find("add a slider or the step transport and link it to a view") !=
                  std::string::npos);
        }
    }
    CHECK(saw_continuous_warning);
    CHECK(pending_approval_to_json(pending[0])["review"] == review);
    CHECK(f.text() == before);
    CHECK(f.lines() == lines);
    CHECK(f.steps() == steps);

    // Approved: it runs, is journaled under the agent and becomes a step.
    const CommandResult approved = f.s->registry().approve(parked.approval);
    REQUIRE(approved.ok);
    CHECK(approved.result()["diff"] == diff);
    CHECK(f.title() == std::optional<std::string>("From the agent"));
    JournalRead read = f.journal();
    REQUIRE(read.events.size() == lines + 1);
    CHECK(read.events.back().origin == kAgent);
    CHECK(read.events.back().ok);
    CHECK(read.events.back().group == "turn-1");
    CHECK(f.steps() == steps + 1);

    // Denied: nothing changes, and the denial is journaled.
    const CommandResult from_mcp = invoke(*f.s, "panel.patch", f.title_patch("From outside"), kMcp);
    REQUIRE(from_mcp.error.code == "command.needs_approval");
    CHECK(f.s->registry().deny(from_mcp.approval).error.code == "command.denied");
    CHECK(f.title() == std::optional<std::string>("From the agent"));
    read = f.journal();
    REQUIRE(read.events.size() == lines + 2);
    CHECK_FALSE(read.events.back().ok);
    CHECK(read.events.back().error == "command.denied");
    CHECK(read.events.back().origin == kMcp);
    CHECK(f.steps() == steps + 1);
    CHECK(f.s->registry().pending_approvals().empty());
}

// A local model sent source.add with each optional argument null. The
// command layer reads such a null as an argument left out, so the call is
// held for review and runs, and the card, the journal and the handler see it
// without the nulls. A null on a required argument is still refused.
TEST_CASE("an agent's call with null optional arguments is reviewed and runs as if they were left out") {
    Fixture f("review-nulls");
    const std::size_t lines = f.lines();
    const json call = {{"id", "lr"}, {"catalog", "table:metrics"}, {"sql", nullptr}, {"from", nullptr},
                       {"transform", nullptr}, {"dry_run", false}};
    const CommandResult parked = invoke(*f.s, "source.add", call, kAgent, "turn-1");
    REQUIRE_MESSAGE(parked.error.code == "command.needs_approval", parked.error.code << " " << parked.error.message);
    const auto pending = f.s->registry().pending_approvals();
    REQUIRE(pending.size() == 1);
    const json understood = {{"id", "lr"}, {"catalog", "table:metrics"}, {"dry_run", false}};
    CHECK(pending[0].invocation.args == understood);
    const std::string diff = pending[0].review["diff"].get<std::string>();
    CHECK(diff.find("+id = \"lr\"") != std::string::npos);
    CHECK(diff.find("null") == std::string::npos);
    REQUIRE(f.s->registry().approve(parked.approval).ok);
    CHECK(f.s->open_blueprint()->blueprint.find_source("lr") != nullptr);
    const JournalRead read = f.journal();
    REQUIRE(read.events.size() == lines + 1);
    CHECK(read.events.back().name == "source.add");
    CHECK(read.events.back().args == understood);

    // A null on a required argument is refused as before, and not journaled as a change.
    CHECK(err(*f.s, "source.add", {{"id", nullptr}, {"catalog", "table:metrics"}}, kAgent) == "command.invalid_args");
    CHECK(f.s->registry().pending_approvals().empty());
}

TEST_CASE("a dry run, an edit of a preview, an edit that changes nothing and one that fails need no review") {
    Fixture f("review-exempt");
    const std::size_t lines = f.lines();
    const json dry = ok(*f.s, "panel.patch", {{"id", "loss"}, {"patch", {{"title", "Dry"}}}, {"dry_run", true}}, kAgent);
    CHECK(dry["applied"] == false);
    CHECK(dry["diff"].get<std::string>().find("+title = \"Dry\"") != std::string::npos);
    // An edit that leaves the open blueprint as it is: an empty diff, run at once.
    ok(*f.s, "panel.patch", {{"id", "loss"}, {"patch", {{"title", nullptr}}}}, kMcp);
    CHECK(err(*f.s, "panel.patch", {{"id", "nope"}, {"patch", {{"title", "X"}}}}, kAgent) == "panel.not_found");
    CHECK(err(*f.s, "source.add", {{"id", "bad"}, {"from", "missing"}}, kAgent) == "blueprint.unknown_source");
    CommandInvocation in_preview;
    ok(*f.s, "preview.begin", {{"id", "p"}});
    in_preview.name = "panel.patch";
    in_preview.args = f.title_patch("Preview");
    in_preview.origin = kAgent;
    in_preview.preview = "p";
    CHECK(f.s->invoke(in_preview).ok);
    CHECK(f.s->registry().pending_approvals().empty());
    // The person commits the preview: the person's act, so no review.
    ok(*f.s, "preview.commit", {{"id", "p"}}, kUi);
    CHECK(f.title() == std::optional<std::string>("Preview"));
    // The two failures were journaled as failures; the reads and the dry run were not.
    const JournalRead read = f.journal();
    std::size_t failures = 0;
    for (std::size_t i = lines; i < read.events.size(); ++i) failures += read.events[i].ok ? 0 : 1;
    CHECK(failures == 2);
}

TEST_CASE("review is set per origin and review.status tells each caller") {
    Fixture f("review-settings");
    for (CommandOrigin o : {CommandOrigin::ui, CommandOrigin::builder, kAgent, kMcp, kApi}) {
        const json status = ok(*f.s, "review.status", json::object(), o);
        CHECK(status["origin"] == command_origin_name(o));
        CHECK(status["blueprint_edits"] == (o == kAgent || o == kMcp));
        CHECK(status["destructive"] == (o == kAgent || o == kMcp || o == kApi));
    }
    f.s->set_review(kAgent, false);
    f.s->set_review(kApi, true);
    CHECK(ok(*f.s, "review.status", json::object(), kAgent)["blueprint_edits"] == false);
    ok(*f.s, "panel.patch", f.title_patch("Unreviewed"), kAgent);
    CHECK(invoke(*f.s, "panel.patch", f.title_patch("Reviewed"), kApi).error.code == "command.needs_approval");
    CHECK(f.s->review().api);
    CHECK_FALSE(f.s->review().agent);

    // A session opened with other settings starts with them.
    SessionOptions options;
    options.review = ReviewSettings{false, false, false, false, false};
    auto opened = Session::open(caliper_test::format_checks, fresh_dir("review-settings-off") + "/workspace", options);
    REQUIRE(opened.error.ok());
    ok(*opened.session, "blueprint.new", json::object(), kMcp);
    ok(*opened.session, "source.add", {{"id", "one"}, {"sql", "SELECT 1 AS one"}}, kMcp);
}

TEST_CASE("an approval after the open blueprint changed applies only the change that was shown") {
    Fixture f("review-changed");
    // A change elsewhere: the shown change still applies, and both stay.
    const CommandResult a = invoke(*f.s, "panel.patch", f.title_patch("Shown"), kAgent);
    REQUIRE(a.error.code == "command.needs_approval");
    ok(*f.s, "source.add", {{"id", "q"}, {"sql", "SELECT 1 AS one"}}, kUi);
    REQUIRE(f.s->registry().approve(a.approval).ok);
    CHECK(f.title() == std::optional<std::string>("Shown"));
    CHECK(f.s->open_blueprint()->blueprint.find_source("q") != nullptr);

    // The same value changed meanwhile: the change would differ from the one
    // shown, so it is refused, journaled as a failure, and files no step.
    const CommandResult b = invoke(*f.s, "panel.patch", f.title_patch("Agent's"), kAgent);
    REQUIRE(b.error.code == "command.needs_approval");
    ok(*f.s, "panel.patch", f.title_patch("Person's"), kUi);
    const std::size_t lines = f.lines();
    const std::size_t steps = f.steps();
    CHECK(f.s->registry().approve(b.approval).error.code == "history.conflict");
    CHECK(f.title() == std::optional<std::string>("Person's"));
    CHECK(f.lines() == lines + 1);
    CHECK(f.journal().events.back().error == "history.conflict");
    CHECK(f.steps() == steps);

    // What the edit changes is gone: refused too.
    const CommandResult c = invoke(*f.s, "panel.patch", f.title_patch("Gone"), kAgent);
    REQUIRE(c.error.code == "command.needs_approval");
    ok(*f.s, "panel.remove", {{"id", "loss"}}, kUi);
    CHECK(f.s->registry().approve(c.approval).error.code == "history.conflict");

    // Another blueprint opened meanwhile: refused.
    const CommandResult d = invoke(*f.s, "source.add", {{"id", "z"}, {"sql", "SELECT 2 AS two"}}, kMcp);
    REQUIRE(d.error.code == "command.needs_approval");
    ok(*f.s, "blueprint.new", json::object(), kUi);
    CHECK(f.s->registry().approve(d.approval).error.code == "history.conflict");
    CHECK(f.s->open_blueprint()->blueprint.sources.empty());
}

namespace {

// A host that serves camera.set alone and answers the orbit that it gets.
struct CameraHost : SessionHost {
    static CommandOutput none() { return CommandOutput::fail(Error("command.not_available", "This host serves camera.set.")); }
    CommandOutput app_info() override { return none(); }
    CommandOutput app_instruments() override { return none(); }
    CommandOutput app_launch(const std::string&) override { return none(); }
    CommandOutput render_panel(const blueprint::Blueprint&, const PanelData&, int, int) override { return none(); }
    CommandOutput capture_frame() override { return none(); }
    CommandOutput camera_command(const std::string&, const json& args) override {
        return CommandOutput::ok({{"orbit", args.at("orbit")}});
    }
};

// Each file of the workspace that a person saves, by its path. The app keeps its own records in the folders `journal`
// and `session` and in the database workspace.duckdb.
std::map<std::string, std::string> saved_files(const std::string& ws) {
    std::map<std::string, std::string> out;
    for (auto it = fs::recursive_directory_iterator(ws); it != fs::recursive_directory_iterator(); ++it) {
        const std::string path = fs::relative(it->path(), ws).generic_string();
        if (path == "journal" || path == "session") it.disable_recursion_pending();
        else if (it->is_regular_file() && path.rfind("workspace.duckdb", 0) != 0) out[path] = read_text(it->path().string());
    }
    return out;
}

// Runs a command as an agent on one connection, which owns its requests and its jobs.
CommandResult from_agent(Fixture& f, const std::string& name, json args, bool follow = true) {
    CommandInvocation inv;
    inv.name = name;
    inv.args = std::move(args);
    inv.origin = kMcp;
    inv.connection = "agent";
    CommandResult r = f.s->invoke(std::move(inv));
    return follow ? f.s->follow_job(std::move(r)) : r;
}

// One call of a command by an agent. `refusal` is the code of a command that refuses each agent.
struct AgentCall {
    std::function<CommandResult(Fixture&)> run;
    std::string refusal = {};
};

AgentCall call(const std::string& name, json args, std::string refusal = {}) {
    return {[=](Fixture& f) { return from_agent(f, name, args); }, std::move(refusal)};
}

}  // namespace

// The person decides on each change of the open blueprint and of a saved file. A command whose row in
// registry/commands.toml asks for no review must change neither. A new command of this kind needs a call here.
TEST_CASE("a command that needs no review changes neither the open blueprint nor a saved file") {
    const std::map<std::string, AgentCall> calls = {
        {"approval.cancel", {[](Fixture& f) {
             const CommandResult asked = from_agent(f, "panel.patch", f.title_patch("Asked"));
             REQUIRE(asked.error.code == "command.needs_approval");
             return from_agent(f, "approval.cancel", {{"approval", asked.approval}});
         }}},
        {"camera.set", call("camera.set", {{"panel", "world"}, {"orbit", {{"target", {0.0, 0.0, 0.0}}, {"distance", 3.5}, {"azimuth", 40.0}, {"elevation", 25.0}}}})},
        {"control.set", call("control.set", {{"id", "gain"}, {"value", 40}})},
        {"cursor.set", call("cursor.set", {{"step", 2}})},
        {"cursor.step", call("cursor.step", {{"count", -1}})},
        {"data.import", call("data.import", {{"paths", {"data/more.csv"}}})},
        {"job.cancel", {[](Fixture& f) {
             const CommandResult job = from_agent(f, "data.import", {{"paths", {"data/more.csv"}}}, false);
             REQUIRE(job.ok);
             return from_agent(f, "job.cancel", {{"job", job.result().at("job")}});
         }}},
        {"piece.copy", call("piece.copy", {{"name", "points"}, {"as", "glow_points"}})},
        {"preview.commit", call("preview.commit", {{"id", "p"}}, "preview.not_allowed")},
        {"run.fork", call("run.fork", {{"run", "train-1"}}, "run.fork_unavailable")},
        {"selection.set", call("selection.set", {{"panel", "world"}, {"entity", "dots"}, {"index", 1}})},
        {"state.set", call("state.set", {{"id", "level"}, {"value", 0.75}})},
    };
    for (const CommandDescriptor& d : command_table()) {
        CAPTURE(d.name);
        const bool unreviewed = d.agents && d.effect != CommandEffect::read && !d.needs_approval;
        CHECK((calls.count(d.name) == 1) == unreviewed);
    }

    for (const auto& entry : calls) {
        const std::string& name = entry.first;
        const AgentCall& agent_call = entry.second;
        CAPTURE(name);
        Fixture f("review-none-" + name);
        write_text(f.ws + "/data/more.csv", "step,loss\n0,3.0\n");
        write_safetensors_f32(f.ws + "/data/cloud.safetensors", "p", {2, 3}, {0, 0, 0, 1, 1, 1});
        ok(*f.s, "data.import", {{"paths", {"data/cloud.safetensors"}}});
        ok(*f.s, "source.add", {{"id", "cloud"}, {"catalog", "tensor:cloud_p"}});
        ok(*f.s, "source.add", {{"id", "act"}, {"catalog", "live:act"}});
        ok(*f.s, "blueprint.set_text", {{"text", f.text() + panel_text("world", "scene", "scene = \"live:model\"")}});
        ok(*f.s, "entity.set", {{"panel", "world"}, {"entity", {{"path", "dots"}, {"draw", "points"}, {"bind", {{"positions", "cloud"}}}}}});
        ok(*f.s, "state.create", {{"id", "level"}, {"type", "number"}, {"default", 0.25}});
        ok(*f.s, "control.create", {{"id", "gain"}, {"kind", "slider"}, {"bind", "value"},
                                    {"options", {{"min", 0}, {"max", 100}, {"step", 5}, {"value", 10}}}});
        ok(*f.s, "instrument.save", {{"id", "dash"}});
        ok(*f.s, "preview.begin", {{"id", "p"}});
        CommandInvocation edit;
        edit.name = "panel.patch";
        edit.args = f.title_patch("Preview");
        edit.origin = kAgent;
        edit.preview = "p";
        REQUIRE(f.s->invoke(edit).ok);
        f.s->set_host(std::make_shared<CameraHost>());
        for (int step : {1, 2, 3}) {
            TensorResult value = TensorData::allocate(DType::f32, {1});
            REQUIRE(value.error.ok());
            *reinterpret_cast<float*>(value.tensor.mutable_data()) = float(step);
            f.s->history().append("live:act", step, value.tensor);
        }

        const std::string text = f.text();
        const auto files = saved_files(f.ws);
        const CommandResult r = agent_call.run(f);
        INFO(r.error.code << " at " << r.error.where << ": " << r.error.message);
        if (agent_call.refusal.empty()) REQUIRE(r.ok);
        else CHECK(r.error.code == agent_call.refusal);
        CHECK(f.text() == text);
        const auto after = saved_files(f.ws);
        for (const auto& file : files) {
            CAPTURE(file.first);
            const auto kept = after.find(file.first);
            REQUIRE(kept != after.end());
            CHECK(kept->second == file.second);
        }
        f.s->set_host(nullptr);
    }
}

TEST_CASE("an edit keeps its comparison while later reviews finish") {
    Fixture f("review-lifetime");
    auto& registry = f.s->registry();
    const auto first = invoke(*f.s, "panel.patch", f.title_patch("First"), kAgent);
    REQUIRE(first.error.code == "command.needs_approval");

    // The 257 later reviews exceed the former capacity of 256 comparisons.
    for (int i = 0; i < 257; ++i) {
        const auto later = invoke(*f.s, "panel.patch", f.title_patch("Later"), kAgent);
        REQUIRE(later.error.code == "command.needs_approval");
        REQUIRE(registry.deny(later.approval).error.code == "command.denied");
    }
    bool stale = false;
    SUBCASE("the person changed the same title") {
        ok(*f.s, "panel.patch", f.title_patch("New title"), kUi);
        stale = true;
    }
    SUBCASE("the original change still applies") {}
    const auto before = f.text();
    const auto steps = f.steps();
    const auto result = registry.approve(first.approval);
    const auto decisions = f.s->events().read(0, EventFilter{{EventKind::approval}, {}}, EventRing::kCapacity);
    REQUIRE_FALSE(decisions.events.empty());
    const auto decision = event_json(decisions.events.back());
    CHECK(decision.at("approval") == first.approval);
    CHECK(decision.at("state") == "allowed");
    if (stale) {
        CHECK(result.error.code == "history.conflict");
        CHECK(f.text() == before);
        CHECK(f.journal().events.back().error == "history.conflict");
        CHECK(f.steps() == steps);
    } else {
        REQUIRE(result.ok);
        CHECK(f.title() == std::optional<std::string>("First"));
        CHECK(registry.approve(first.approval).error.code == "command.unknown_approval");
        CHECK(f.steps() == steps + 1);
    }
}

TEST_CASE("a refused edit leaves no comparison for a later request with the same id") {
    Fixture f("review-refused");
    CommandInvocation edit;
    edit.id = "title";
    edit.name = "panel.patch";
    edit.origin = kAgent;
    edit.args = f.title_patch("New title");
    const auto first = f.s->invoke(edit);
    REQUIRE(first.error.code == "command.needs_approval");
    CHECK(f.s->registry().deny(first.approval).error.code == "command.denied");
    ok(*f.s, "panel.patch", f.title_patch("Changed"), kUi);
    const auto second = f.s->invoke(edit);
    REQUIRE(second.error.code == "command.needs_approval");
    REQUIRE(f.s->registry().approve(second.approval).ok);
    CHECK(f.title() == std::optional<std::string>("New title"));
}

TEST_CASE("a session close releases all pending edit cards") {
    Fixture f("review-close");
    for (const auto origin : {kAgent, kMcp})
        REQUIRE(invoke(*f.s, "panel.patch", f.title_patch("Pending"), origin).error.code == "command.needs_approval");
    REQUIRE(f.s->registry().pending_approvals().size() == 2);
    f.s->close();
    CHECK(f.s->registry().pending_approvals().empty());
}

TEST_CASE("an approved edit without its comparison changes nothing") {
    Fixture f("review-missing");
    f.s->registry().set_approval_review({});
    const auto before = f.text();
    const auto steps = f.steps();
    const auto edit = invoke(*f.s, "panel.patch", f.title_patch("Missing"), kAgent);
    REQUIRE(edit.error.code == "command.needs_approval");
    CHECK(f.s->registry().approve(edit.approval).error.code == "history.conflict");
    CHECK(f.text() == before);
    CHECK(f.steps() == steps);
}
