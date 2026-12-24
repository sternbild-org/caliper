// Tests of the review of blueprint edits in the command layer: for each origin
// through the session and its registry, an edit that changes the open blueprint is
// parked with its diff and the validator's warnings, then approved or denied,
// while a dry run, an edit of a preview, an edit that changes nothing and one
// that fails run at once; an approval after the open blueprint changed applies only
// the change that was shown. The stand-in host returns the ID and prints each
// approval with its diff. The journal and the history are checked after each
// outcome.
#include <core/platform/subprocess.h>
#include <core/session/command_server.h>
#include <core/session/session.h>

#include <core/commands/journal.h>

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <map>
#include <thread>

#include "core/session/tests/helpers.h"
#include "../../../../tests/support/test_wait.h"

using namespace caliper_builder;
using namespace session_test;
using nlohmann::json;

namespace {

const CommandOrigin kUi = CommandOrigin::ui;
const CommandOrigin kAgent = CommandOrigin::agent;
const CommandOrigin kMcp = CommandOrigin::mcp;
const CommandOrigin kApi = CommandOrigin::api;

// A workspace with a metrics table and an open blueprint of one series panel.
struct Fixture {
    std::string ws;
    std::unique_ptr<Session> s;

    explicit Fixture(const std::string& name) {
        ws = fresh_dir(name) + "/workspace";
        write_text(ws + "/data/metrics.csv", "step,loss\n0,1.0\n1,0.5\n2,0.25\n");
        s = open_session(ws);
        ok(*s, "data.import", {{"paths", {"data/metrics.csv"}}});
        ok(*s, "blueprint.new");
        ok(*s, "source.add", {{"id", "m"}, {"catalog", "table:metrics"}});
        ok(*s, "panel.create", {{"id", "loss"}, {"primitive", "series"}, {"bind", {{"x", "m.step"}, {"y", "m.loss"}}}});
    }

    JournalRead journal() const { return read_journal(ws + "/journal/commands.jsonl"); }
    std::size_t lines() const { return journal().events.size(); }
    std::size_t steps() const { return s->registry().history_state().undo.size(); }
    std::string text() const { return s->open_blueprint()->text; }
    std::optional<std::string> title() const { return s->open_blueprint()->blueprint.find_panel("loss")->title; }

    json title_patch(const std::string& title) const { return {{"id", "loss"}, {"patch", {{"title", title}}}}; }
};

#ifndef _WIN32
// Reads one line of a child's standard output.
std::string read_line(acp::Process& p, std::string& pending, int timeout_ms) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(caliper_test::scaled_wait(timeout_ms));
    for (;;) {
        const auto eol = pending.find('\n');
        if (eol != std::string::npos) {
            std::string line = pending.substr(0, eol);
            pending.erase(0, eol + 1);
            return line;
        }
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
        if (left.count() <= 0) return {};
        char buf[4096];
        std::size_t got = 0;
        const acp::IoStatus st = p.read_stdout(buf, sizeof buf, &got, static_cast<int>(left.count()));
        if (st == acp::IoStatus::ok) pending.append(buf, got);
        else if (st != acp::IoStatus::timeout) return {};
    }
}
#endif

}  // namespace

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
    auto opened = Session::open(fresh_dir("review-settings-off") + "/workspace", options);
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

#ifndef _WIN32
TEST_CASE("the stand-in host reviews the origins --review names and prints each approval with its diff") {
    const std::string root = fresh_dir("review-host");
    const std::string ws = root + "/workspace";
    acp::SpawnOptions so;
    so.argv = {CALIPER_BUILDER_HOST_EXE, "--workspace", ws, "--api-dir", root + "/api", "--approve", "ask", "--review",
               "mcp"};
    Error e;
    std::unique_ptr<acp::Process> host = acp::Process::spawn(so, &e);
    REQUIRE_MESSAGE(host, e.message);
    const std::string api_file = root + "/api/api.json";
    for (int i = 0; i < 400 && !fs::exists(api_file); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(25));
    REQUIRE(fs::exists(api_file));
    const json api = json::parse(read_text(api_file));
    const int port = api["port"].get<int>();
    const std::string token = api["token"].get<std::string>();
    auto post = [&](const std::string& name, const json& args, const std::string& origin) {
        return http(port, "POST", "/v0/commands/" + name, token, args.dump(), {"X-Caliper-Origin: " + origin}, 30000)
            .json_body();
    };
    std::string pending;
    auto call_and_decide = [&](const std::string& name, const json& args, const std::string& decision) {
        const json reply = post(name, args, "mcp");
        REQUIRE(reply["error"]["code"] == "command.needs_approval");
        const json line = json::parse(read_line(*host, pending, 20000), nullptr, false);
        REQUIRE(line.is_object());
        CHECK(line["name"] == name);
        CHECK(line["origin"] == "mcp");
        CHECK_FALSE(line.contains("decided"));
        REQUIRE(line["review"].is_object());
        CHECK(line["review"]["diff"].get<std::string>().find("+id = \"" + args["id"].get<std::string>() + "\"") !=
              std::string::npos);
        const auto line_cursor = post("events.wait", {{"snapshot", true}, {"kinds", {"approval"}}}, "mcp")
                                     .at("result").at("cursor");
        const std::string answer = decision + " " + line["approval"].get<std::string>() + "\n";
        CHECK(host->write_stdin_all(answer.data(), answer.size(), 5000) == acp::IoStatus::ok);
        CHECK(reply["error"]["approval"] == line["approval"]);
        const json page = post("events.wait", {{"cursor", line_cursor}, {"kinds", {"approval"}}, {"follow", true}}, "mcp");
        const auto& events = page.at("result").at("events");
        REQUIRE(events.size() == 1);
        CHECK(events.front()["approval"] == line["approval"]);
        CHECK(events.front()["state"] == (decision == "allow" ? "allowed" : "denied"));
    };
    CHECK(post("blueprint.new", json::object(), "mcp")["ok"] == true);  // replaces the document; no diff to review
    call_and_decide("source.add", {{"id", "one"}, {"sql", "SELECT 1 AS one"}}, "allow");
    call_and_decide("source.add", {{"id", "two"}, {"sql", "SELECT 2 AS two"}}, "deny");
    CHECK(post("review.status", json::object(), "mcp")["result"]["blueprint_edits"] == true);
    // The token is for mcp: a request cannot become agent or api.
    CHECK(http(port, "POST", "/v0/commands/blueprint.get", token, "{}", {"X-Caliper-Origin: agent"}).status == 400);
    CHECK(http(port, "POST", "/v0/commands/blueprint.get", token, "{}", {"X-Caliper-Origin: api"}).status == 400);
    const acp::ExitStatus status = host->terminate(10000);
    CHECK(status.exited);
    CHECK(status.code == 0);

    // A host whose token is for the agent origin, which --review does not
    // name: the agent's edit runs at once, and its journal line says agent.
    {
        const std::string root2 = fresh_dir("review-host-agent");
        acp::SpawnOptions as_agent;
        as_agent.argv = {CALIPER_BUILDER_HOST_EXE, "--workspace", root2 + "/workspace", "--api-dir", root2 + "/api",
                         "--origin", "agent", "--approve", "ask", "--review", "mcp"};
        std::unique_ptr<acp::Process> agent_host = acp::Process::spawn(as_agent, &e);
        REQUIRE_MESSAGE(agent_host, e.message);
        const std::string api2 = root2 + "/api/api.json";
        for (int i = 0; i < 400 && !fs::exists(api2); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(25));
        REQUIRE(fs::exists(api2));
        const json a2 = json::parse(read_text(api2));
        auto post2 = [&](const std::string& name, const json& args) {
            return http(a2["port"].get<int>(), "POST", "/v0/commands/" + name, a2["token"].get<std::string>(),
                        args.dump(), {}, 30000)
                .json_body();
        };
        CHECK(post2("blueprint.new", json::object())["ok"] == true);
        CHECK(post2("source.add", {{"id", "three"}, {"sql", "SELECT 3 AS three"}})["ok"] == true);
        CHECK(post2("review.status", json::object())["result"]["origin"] == "agent");
        CHECK(post2("review.status", json::object())["result"]["blueprint_edits"] == false);
        CHECK(agent_host->terminate(10000).code == 0);
        CHECK(read_journal(root2 + "/workspace/journal/commands.jsonl").events.back().origin == CommandOrigin::agent);
    }

    // Unknown origins are refused at start, for --review and for --origin.
    for (const std::vector<std::string>& extra :
         {std::vector<std::string>{"--review", "mcp,robot"}, std::vector<std::string>{"--origin", "ui"}}) {
        acp::SpawnOptions bad;
        bad.argv = {CALIPER_BUILDER_HOST_EXE, "--workspace", ws, "--api-dir", root + "/api"};
        bad.argv.insert(bad.argv.end(), extra.begin(), extra.end());
        std::unique_ptr<acp::Process> refused = acp::Process::spawn(bad, &e);
        REQUIRE(refused);
        acp::ExitStatus refused_status;
        CHECK(refused->wait_for(10000, &refused_status));
        CHECK(refused_status.code == 2);
    }
}
#endif
