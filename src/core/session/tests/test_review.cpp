#include "core/session/tests/review_fixture.h"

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
    CHECK(parked.error.message.find("reviews") != std::string::npos);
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
    CHECK(approved.result["diff"] == diff);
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
