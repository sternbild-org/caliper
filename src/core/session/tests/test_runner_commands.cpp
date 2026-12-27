#include "core/session/tests/runner_commands_fixture.h"

TEST_CASE("runner commands: a session without a model runner answers command.not_available") {
    auto s = open_session(fresh_dir("runner_none") + "/workspace");
    CHECK(s->model_runner() == nullptr);
    CHECK(err(*s, "run.list") == "command.not_available");
    CHECK(err(*s, "run.start", {{"script", "train.py"}}) == "command.not_available");
    CHECK(err(*s, "run.fork", {{"run", "train-1"}}) == kRunForkUnavailable);
    CHECK(err(*s, "run.stop", {{"run", "train-1"}}) == "command.not_available");
    CHECK(err(*s, "run.logs", {{"run", "train-1"}}) == "command.not_available");
    // The run commands of M1 know only the attached script, user, without a runner.
    FakeControl control;
    control.run.attached = true;
    control.run.script = "mine.py";
    s->set_run_control(&control);
    CHECK(ok(*s, "run.state", {{"run", "user"}})["script"] == "mine.py");
    CHECK(err(*s, "run.state", {{"run", "train-1"}}) == kRunNotFound);
    s->set_run_control(nullptr);
}

TEST_CASE("runner commands: run.start takes only a file of the workspace and checks its id and parameters") {
    Fixture f("runner_start");
    CHECK(err(*f.s, "run.start", {{"script", "missing.py"}}) == kRunScriptRefused);
    CHECK(err(*f.s, "run.start", {{"script", "scripts"}}) == kRunScriptRefused);
    CHECK(err(*f.s, "run.start", {{"script", "../outside.py"}}) == kRunScriptRefused);
    CHECK(err(*f.s, "run.start", {{"script", f.root + "/outside.py"}}) == kRunScriptRefused);
    CHECK(err(*f.s, "run.start", {{"script", "scripts/train.py"}, {"id", "Train_1"}}) == "command.invalid_args");
    json many = json::array();
    for (int i = 0; i < 65; ++i) many.push_back(json{{"name", "p" + std::to_string(i)}, {"value", i}});
    CHECK(err(*f.s, "run.start", {{"script", "scripts/train.py"}, {"params", many}}) == "command.invalid_args");
    CHECK(err(*f.s, "run.start", {{"script", "scripts/train.py"}, {"params", json::array({{{"name", ""}, {"value", 1}}})}}) ==
          "command.invalid_args");
    const json twice = json::array({{{"name", "lr"}, {"value", 1}}, {{"name", "lr"}, {"value", 2}}});
    CHECK(err(*f.s, "run.start", {{"script", "scripts/train.py"}, {"params", twice}}) == "command.invalid_args");
    CHECK(f.runner.starts.empty());

    const json r = approved(*f.s, "run.start",
                            {{"script", "scripts/train.py"}, {"args", {"--epochs", "3"}},
                             {"params", json::array({{{"name", "lr"}, {"value", 0.01}}})}, {"id", "base"}});
    REQUIRE(f.runner.starts.size() == 1);
    const RunStartRequest& req = f.runner.starts[0];
    CHECK(req.script == "scripts/train.py");
    CHECK(req.script_path == std::filesystem::canonical(f.ws + "/scripts/train.py").u8string());
    CHECK(req.args == std::vector<std::string>{"--epochs", "3"});
    CHECK(req.params == json{{"lr", 0.01}});
    CHECK(req.id == "base");
    CHECK(r["run"]["id"] == "base");
    CHECK(r["run"]["state"] == "starting");
    CHECK(r["run"]["managed"] == true);
    CHECK(r["run"]["parent"].is_null());
    CHECK(r["run"]["params"] == json::array({{{"name", "lr"}, {"value", 0.01}}}));
    approved(*f.s, "run.start", {{"script", "scripts/train.py"}});
    CHECK(f.runner.starts.at(1).script == "scripts/train.py");
    CHECK(f.runner.starts.at(1).id.empty());

    const json list = ok(*f.s, "run.list");
    REQUIRE(list["runs"].size() == 2);
    CHECK(list["runs"][0]["id"] == "base");
}

TEST_CASE("runner commands: start shows a card in every mode but Allow all, and no rule removes it") {
    Fixture f("runner_card");
    f.runner.runs.push_back(running("train-1"));
    const json start{{"script", "scripts/train.py"}};
    // mcp in Ask: the card, with no rule on it; approved, the start runs.
    CommandResult r = send(*f.s, "run.start", start, CommandOrigin::mcp, "");
    REQUIRE(r.error.code == "command.needs_approval");
    PendingApproval p = f.s->registry().pending_approvals().at(0);
    CHECK_FALSE(f.s->approval_offers_rules(p.invocation));
    CHECK(f.s->allow_always(p.invocation, RuleScope::session).code == "permissions.no_rule");
    CHECK(f.runner.starts.empty());
    REQUIRE(f.s->registry().approve(p.approval).ok);
    CHECK(f.runner.starts.size() == 1);

    // Allow all runs run.start without a card; run.fork still refuses in the beta.
    REQUIRE(f.s->set_agent_mode(AgentPrincipal::chat, AgentMode::allow_all).ok());
    CHECK(send(*f.s, "run.start", start, CommandOrigin::agent, "chat").ok);
    CHECK(send(*f.s, "run.fork", {{"run", "train-1"}}, CommandOrigin::agent, "chat").error.code == kRunForkUnavailable);
    CHECK(f.runner.starts.size() == 2);
    CHECK(f.runner.forks.empty());
    REQUIRE(f.s->set_agent_mode(AgentPrincipal::mcp, AgentMode::allow_all).ok());
    CHECK(send(*f.s, "run.start", start, CommandOrigin::mcp, "").ok);
    CHECK(f.runner.starts.size() == 3);
    CHECK(f.s->registry().pending_approvals().empty());
    // The widget agent is not governed: its start still asks.
    CHECK(send(*f.s, "run.start", start, CommandOrigin::agent, "widget").error.code == "command.needs_approval");
    f.s->registry().cancel_pending();
    // Accept edits does not cover them.
    REQUIRE(f.s->set_agent_mode(AgentPrincipal::chat, AgentMode::ask).ok());
    REQUIRE(f.s->set_agent_mode(AgentPrincipal::mcp, AgentMode::accept_edits).ok());
    CHECK(send(*f.s, "run.start", start, CommandOrigin::mcp, "").error.code == "command.needs_approval");
    // The API asks too, and so does the person's own panel (origin ui).
    CHECK(send(*f.s, "run.start", start, CommandOrigin::api, "").error.code == "command.needs_approval");
    CHECK(send(*f.s, "run.start", start, CommandOrigin::ui, "").error.code == "command.needs_approval");
    CHECK(send(*f.s, "run.fork", {{"run", "train-1"}}, CommandOrigin::builder, "").error.code ==
          kRunForkUnavailable);
    f.s->registry().cancel_pending();
    CHECK(f.runner.starts.size() == 3);
    CHECK(f.runner.forks.empty());
    approved(*f.s, "run.start", start, CommandOrigin::builder);
    CHECK(f.runner.starts.size() == 4);
    // A request that its handler refuses gets no card: the reason comes at once.
    CHECK(send(*f.s, "run.start", {{"script", "missing.py"}}, CommandOrigin::mcp, "").error.code == kRunScriptRefused);
    CHECK(send(*f.s, "run.fork", {{"run", "gone"}}, CommandOrigin::mcp, "").error.code == kRunForkUnavailable);
    CHECK(f.s->registry().pending_approvals().empty());

    // Read only refuses them.
    REQUIRE(f.s->set_agent_mode(AgentPrincipal::mcp, AgentMode::read_only).ok());
    CHECK(send(*f.s, "run.start", start, CommandOrigin::mcp, "").error.code == "command.denied");
    CHECK(f.runner.starts.size() == 4);

    // run.stop is a run command of M1's kind: it asks, and a rule can allow it.
    REQUIRE(f.s->set_agent_mode(AgentPrincipal::mcp, AgentMode::ask).ok());
    r = send(*f.s, "run.stop", {{"run", "train-1"}}, CommandOrigin::mcp, "");
    REQUIRE(r.error.code == "command.needs_approval");
    p = f.s->registry().pending_approvals().at(0);
    CHECK(f.s->approval_offers_rules(p.invocation));
    f.s->registry().cancel_pending();
    // The reads run at once.
    CHECK(send(*f.s, "run.list", json::object(), CommandOrigin::mcp, "").ok);
    CHECK(send(*f.s, "run.logs", {{"run", "train-1"}}, CommandOrigin::mcp, "").ok);
}

// approval.decide is the card's Approve and Deny as a command: from the
// person's own UI only (origin ui, the app and its browser session), through
// the queue as the buttons go, so the decided start runs at the next drain.
TEST_CASE("runner commands: approval.decide approves or denies a start's card, from origin ui only") {
    Fixture f("runner_decide");
    const json start{{"script", "scripts/train.py"}};
    const CommandResult parked = send(*f.s, "run.start", start, CommandOrigin::ui, "");
    REQUIRE(parked.error.code == "command.needs_approval");
    const json approve{{"approval", parked.approval}, {"decision", "approve"}};
    for (const CommandOrigin o : {CommandOrigin::api, CommandOrigin::builder, CommandOrigin::agent, CommandOrigin::mcp,
                                  CommandOrigin::viewer}) {
        CAPTURE(command_origin_name(o));
        CHECK(send(*f.s, "approval.decide", approve, o, o == CommandOrigin::agent ? "chat" : "").error.code ==
              "command.not_allowed");
    }
    f.s->queue().drain();
    CHECK(f.runner.starts.empty());
    REQUIRE(f.s->registry().pending_approvals().size() == 1);

    const CommandResult decided = send(*f.s, "approval.decide", approve, CommandOrigin::ui, "");
    REQUIRE(decided.ok);
    CHECK(decided.result() == approve);
    f.s->queue().drain();
    CHECK(f.runner.starts.size() == 1);
    const std::optional<CommandResult> outcome = f.s->queue().approval_outcome(parked.approval);
    REQUIRE(outcome);
    CHECK(outcome->ok);

    const CommandResult again = send(*f.s, "run.start", start, CommandOrigin::ui, "");
    REQUIRE(again.error.code == "command.needs_approval");
    REQUIRE(send(*f.s, "approval.decide", {{"approval", again.approval}, {"decision", "deny"}}, CommandOrigin::ui, "").ok);
    f.s->queue().drain();
    CHECK(f.runner.starts.size() == 1);
    const std::optional<CommandResult> denied = f.s->queue().approval_outcome(again.approval);
    REQUIRE(denied);
    CHECK(denied->error.code == "command.denied");
    // A card already decided, or none, is not decided again.
    CHECK(send(*f.s, "approval.decide", approve, CommandOrigin::ui, "").error.code == "command.unknown_approval");
}

// The side chat's commands are the person's own, as approval.decide is
// (chat_control.h): only the origin ui reaches the app's chat control. The
// agent's own chat token, a UI piece (origin agent, client piece), outside
// agents, a program with the api token, the builder and the viewer link are
// refused before the control is asked.
TEST_CASE("runner commands: the side chat's commands run from origin ui only, through the app's chat control") {
    Fixture f("runner_chat");
    struct FakeChat final : ChatControl {
        std::vector<std::string> calls;
        json read(std::uint64_t since, std::size_t max_bytes) override {
            calls.push_back("read " + std::to_string(since) + " " + std::to_string(max_bytes));
            return {{"header", {{"state", "ready"}, {"agent", "Stub"}, {"version", ""}, {"agent_mode", ""}, {"tag", ""},
                                {"stalled", false}, {"note", ""}, {"caliper_mode", "Ask"}}},
                    {"stamp", 3},
                    {"trim_stamp", 0},
                    {"items", json::array({{{"serial", 1}, {"stamp", 3}, {"turn", 1}, {"kind", "person"}, {"text", "hi"}}})},
                    {"more", false},
                    {"reset", false}};
        }
        Error send(const std::string& text, std::string* state) override {
            calls.push_back("send " + text);
            *state = "running";
            return {};
        }
        std::string cancel() override {
            calls.push_back("cancel");
            return "cancelling";
        }
        Error answer(std::uint64_t item, const std::string& option, std::string* answer) override {
            calls.push_back("answer " + std::to_string(item) + " " + option);
            if (option != "allow") return Error(caliper_codes::kAcpUnknownOption, "No such option.");
            *answer = "Allow";
            return {};
        }
    };
    const std::vector<std::pair<std::string, json>> commands = {
        {"chat.get", {{"since", 2}}}, {"chat.send", {{"text", "hi"}}}, {"chat.cancel", json::object()},
        {"chat.answer", {{"item", 4}, {"option", "allow"}}}};
    // Without the app's control the commands have nothing to act on.
    for (const auto& [name, args] : commands)
        CHECK(send(*f.s, name, args, CommandOrigin::ui, "").error.code == "command.not_available");

    FakeChat chat;
    f.s->set_chat_control(&chat);
    const std::vector<std::pair<CommandOrigin, std::string>> others = {
        {CommandOrigin::agent, "chat"}, {CommandOrigin::agent, "piece"}, {CommandOrigin::mcp, ""},
        {CommandOrigin::api, ""},       {CommandOrigin::builder, ""},    {CommandOrigin::viewer, ""}};
    for (const auto& [origin, client] : others)
        for (const auto& [name, args] : commands) {
            CAPTURE(command_origin_name(origin));
            CAPTURE(client);
            CAPTURE(name);
            const CommandResult r = send(*f.s, name, args, origin, client);
            CHECK(r.error.code == "command.not_allowed");
            CHECK(r.error.where == "origin");
        }
    CHECK(chat.calls.empty());

    // From the person's own UI the arguments reach the control, and each
    // result passes its schema (open_session checks results).
    CommandResult r = send(*f.s, "chat.get", {{"since", 2}}, CommandOrigin::ui, "");
    REQUIRE(r.ok);
    CHECK(r.result()["items"][0]["text"] == "hi");
    r = send(*f.s, "chat.send", {{"text", "hi"}}, CommandOrigin::ui, "");
    REQUIRE(r.ok);
    CHECK(r.result() == json{{"state", "running"}});
    r = send(*f.s, "chat.cancel", json::object(), CommandOrigin::ui, "");
    CHECK(r.result() == json{{"state", "cancelling"}});
    r = send(*f.s, "chat.answer", {{"item", 4}, {"option", "allow"}}, CommandOrigin::ui, "");
    CHECK(r.result() == json{{"item", 4}, {"answer", "Allow"}});
    r = send(*f.s, "chat.answer", {{"item", 4}, {"option", "never"}}, CommandOrigin::ui, "");
    CHECK(r.error.code == "acp.unknown_option");
    CHECK(r.error.where == "args.option");
    REQUIRE(chat.calls.size() == 5);
    CHECK(chat.calls[0].rfind("read 2 ", 0) == 0);   // a page bounded in bytes
    CHECK(chat.calls[1] == "send hi");
    CHECK(chat.calls[2] == "cancel");
    CHECK(chat.calls[3] == "answer 4 allow");
    // A message left empty is refused by its schema before the control is asked.
    CHECK(send(*f.s, "chat.send", {{"text", ""}}, CommandOrigin::ui, "").error.code == "command.invalid_args");
    CHECK(chat.calls.size() == 5);
    f.s->set_chat_control(nullptr);
}

// The browser page (origin ui, client browser) decides only the card of a run
// start or fork that it asked for in its own session: an agent's card, the
// app's own, another session's and a review of its own edit stay the app's.
TEST_CASE("runner commands: the browser page's approval.decide decides only its own session's start or fork") {
    Fixture f("runner_decide_browser");
    f.runner.runs.push_back(running("train-1"));
    auto browser = [&](const std::string& name, json args, const std::string& connection) {
        CommandInvocation inv;
        inv.name = name;
        inv.args = std::move(args);
        inv.origin = CommandOrigin::ui;
        inv.client = "browser";
        inv.connection = connection;
        return f.s->invoke(std::move(inv));
    };
    auto decide = [&](const std::string& approval, const std::string& session) {
        return browser("approval.decide", {{"approval", approval}, {"decision", "approve"}}, session);
    };
    const json start{{"script", "scripts/train.py"}};
    const CommandResult agents = send(*f.s, "run.start", start, CommandOrigin::mcp, "");
    const CommandResult apps = send(*f.s, "run.start", start, CommandOrigin::ui, "");
    const CommandResult others = browser("run.start", start, "7");
    const CommandResult own = browser("run.start", start, "8");
    const CommandResult fork = browser("run.fork", {{"run", "train-1"}}, "8");
    CHECK(fork.error.code == kRunForkUnavailable);
    CHECK(fork.error.message == "Caliper cannot fork a run.");
    for (const CommandResult* r : {&agents, &apps, &others, &own}) REQUIRE(r->error.code == "command.needs_approval");
    // A review of its own edit asks too when the person reviews the UI's edits.
    REQUIRE(browser("blueprint.new", {{"title", "Dash"}}, "8").ok);
    f.s->set_review(CommandOrigin::ui, true);
    const CommandResult edit = browser("layout.lock", {{"locked", true}}, "8");
    REQUIRE(edit.error.code == "command.needs_approval");
    for (const CommandResult* r : {&agents, &apps, &others, &edit}) {
        CAPTURE(r->approval);
        CHECK(decide(r->approval, "8").error.code == "command.not_allowed");
    }
    CHECK(decide(own.approval, "").error.code == "command.not_allowed");
    REQUIRE(decide(own.approval, "8").ok);
    f.s->queue().drain();
    CHECK(f.runner.starts.size() == 1);
    CHECK(f.runner.forks.empty());
    // The app decides any card, as its buttons do.
    REQUIRE(send(*f.s, "approval.decide", {{"approval", agents.approval}, {"decision", "deny"}}, CommandOrigin::ui, "").ok);
    f.s->queue().drain();
    CHECK(f.s->registry().pending_approvals().size() == 3);
    f.s->registry().cancel_pending();
    // The journal names the browser page as the client of its commands.
    const auto journal = read_journal(f.ws + "/journal/commands.jsonl");
    const auto made = std::find_if(journal.events.begin(), journal.events.end(),
                                   [](const JournalEvent& e) { return e.name == "blueprint.new" && e.event == "do"; });
    REQUIRE(made != journal.events.end());
    CHECK(made->origin == CommandOrigin::ui);
    CHECK(made->client == "browser");
    CHECK(journal_event_to_json(*made)["client"] == "browser");
}

TEST_CASE("runner commands: run.fork, run.stop and run.logs need a managed run and pass their arguments") {
    Fixture f("runner_fork");
    f.runner.runs.push_back(running("train-1"));
    RunEntry ended = running("ended-1");
    ended.state = "exited";
    f.runner.runs.push_back(ended);
    CHECK(err(*f.s, "run.fork", {{"run", "user"}}) == kRunForkUnavailable);
    CHECK(err(*f.s, "run.stop", {{"run", "user"}}) == kRunNotManaged);
    CHECK(err(*f.s, "run.logs", {{"run", "user"}}) == kRunNotManaged);
    CHECK(err(*f.s, "run.fork", {{"run", "nope"}}) == kRunForkUnavailable);
    CHECK(err(*f.s, "run.fork", {{"run", "ended-1"}}) == kRunForkUnavailable);
    CHECK(f.runner.forks.empty());

    const CommandResult fork = send(*f.s, "run.fork",
                                    {{"run", "train-1"}, {"params", json::array({{{"name", "lr"}, {"value", 0.001}}})}},
                                    CommandOrigin::ui, "");
    CHECK_FALSE(fork.ok);
    CHECK(fork.error.code == kRunForkUnavailable);
    CHECK(fork.error.message == "Caliper cannot fork a run.");
    CHECK(f.s->registry().pending_approvals().empty());
    CHECK(f.runner.forks.empty());

    CHECK(ok(*f.s, "run.stop", {{"run", "train-1"}})["run"]["stopping"] == true);
    ok(*f.s, "run.stop", {{"run", "train-1"}, {"kill_after_s", 0}});
    CHECK(err(*f.s, "run.stop", {{"run", "train-1"}, {"kill_after_s", 601}}) == "command.invalid_args");
    REQUIRE(f.runner.stops.size() == 2);
    CHECK(f.runner.stops[0].second == 10.0);
    CHECK(f.runner.stops[1].second == 0.0);

    const json logs = ok(*f.s, "run.logs", {{"run", "train-1"}});
    CHECK(logs["lines"].size() == 2);
    ok(*f.s, "run.logs", {{"run", "train-1"}, {"lines", 200}});
    CHECK(err(*f.s, "run.logs", {{"run", "train-1"}, {"lines", 201}}) == "command.invalid_args");
    REQUIRE(f.runner.log_calls.size() == 2);
    CHECK(f.runner.log_calls[0].second == 50);
    CHECK(f.runner.log_calls[1].second == 200);
}

TEST_CASE("runner commands: the windows offer to stop the run that they show, and never a script of the person") {
    const auto run = [](const char* id, const char* state, bool attached = false) {
        RunEntry entry;
        entry.id = id;
        entry.state = state;
        entry.attached = attached;
        return entry;
    };
    CHECK(run_to_stop({}) == PageStop{});
    for (const char* live : {"starting", "running", "paused"}) CHECK(run_to_stop({run("mnist", live)}).run == "mnist");
    for (const char* ended : {"finished", "exited", "failed"}) CHECK(run_to_stop({run("mnist", ended, true)}) == PageStop{});
    // The run that ended still shows while the next one starts.
    CHECK(run_to_stop({run("mnist", "finished", true), run("mnist-2", "starting")}).run == "mnist-2");
    CHECK(run_to_stop({run("mnist", "running", true), run("mnist-2", "running")}).run == "mnist");
    CHECK(run_to_stop({run("mnist", "running"), run("mnist-2", "running")}).run == "mnist-2");   // after a Detach

    RunEntry stopping = run("mnist", "running", true);
    stopping.stopping = true;
    CHECK(run_to_stop({stopping}) == PageStop{"mnist", true});

    for (const char* state : {"running", "finished"}) {
        RunEntry person = run(kUserRunId, state, true);
        person.managed = false;
        CHECK(run_to_stop({run("mnist", "running"), person}) == PageStop{});
    }
}

TEST_CASE("runner commands: the run commands of M1 act on the run that their argument run names") {
    Fixture f("runner_target");
    FakeControl attached;
    attached.run.attached = true;
    attached.run.script = "mine.py";
    f.s->set_run_control(&attached);
    f.runner.control.run.attached = true;
    f.runner.control.run.control = true;
    f.runner.control.run.script = "scripts/train.py";
    f.runner.control.run.state = "running";
    f.runner.control.run.step = 7;
    RunAction stop;
    stop.name = "caliper.stop";
    f.runner.control.run.actions = {stop};

    // Without run: the attached script, as in M1; the runner is not asked.
    CHECK(ok(*f.s, "run.state")["script"] == "mine.py");
    CHECK(f.runner.controls_asked.empty());
    // With run: the runner's control of that run.
    const json st = ok(*f.s, "run.state", {{"run", "train-1"}});
    CHECK(st["script"] == "scripts/train.py");
    CHECK(st["step"] == 7);
    // A read changes nothing: the app keeps the run that it shows. A command that changes the run also shows it.
    CHECK(f.runner.shown.empty());
    ok(*f.s, "run.action", {{"name", "caliper.stop"}, {"run", "train-1"}});
    CHECK(f.runner.shown == std::vector<std::string>{"train-1"});
    CHECK(f.runner.control.sent == std::vector<std::string>{"run caliper.stop"});
    CHECK(err(*f.s, "run.pause", {{"op", "pause"}, {"run", "other"}}) == kRunNotFound);
    CHECK(f.runner.controls_asked == std::vector<std::string>{"train-1", "train-1", "other"});
    CHECK(attached.sent.empty());
    f.s->set_run_control(nullptr);
}

TEST_CASE("runner commands: run ids are 1 to 40 characters of a-z, 0-9 and -") {
    CHECK(valid_run_id("train-1"));
    CHECK(valid_run_id(std::string(40, 'a')));
    CHECK_FALSE(valid_run_id(""));
    CHECK_FALSE(valid_run_id(std::string(41, 'a')));
    CHECK_FALSE(valid_run_id("Train"));
    CHECK_FALSE(valid_run_id("a_b"));
    CHECK_FALSE(valid_run_id("a/b"));
}

TEST_CASE("runner commands: a runner event keeps its run, parent, exit code and error in events.wait") {
    auto s = open_session(fresh_dir("runner_events") + "/workspace");
    Event e;
    e.kind = EventKind::run;
    e.origin = "script";
    e.fields = {{"change", "runner"}, {"run", "base-2"}, {"state", "failed"}, {"parent", "base"},
                {"exit_code", 1},      {"error", "The script ended with exit code 1."}};
    s->events().push(e);
    const json r = ok(*s, "events.wait", {{"cursor", 0}, {"kinds", {"run"}}, {"timeout_s", 0}});
    REQUIRE(r["events"].size() == 1);
    const json& got = r["events"][0];
    CHECK(got["change"] == "runner");
    CHECK(got["run"] == "base-2");
    CHECK(got["parent"] == "base");
    CHECK(got["exit_code"] == 1);
    CHECK(got["error"] == "The script ended with exit code 1.");
}

TEST_CASE("runner commands: run.start takes the script only as the path that the card shows and that runs") {
    Fixture f("runner_resolved");
    // Another path to the same file gets no card; the error names the path.
    for (const std::string& other : {f.ws + "/scripts/train.py", std::string("./scripts/train.py"),
                                     std::string("scripts/../scripts/train.py"), std::string("scripts//train.py")}) {
        const CommandResult r = send(*f.s, "run.start", {{"script", other}}, CommandOrigin::mcp, "");
        INFO(other << " answered " << r.error.code << ": " << r.error.message);
        CHECK(r.error.code == kRunScriptRefused);
        CHECK(r.error.message.find("scripts/train.py of the workspace") != std::string::npos);
    }
    CHECK(f.s->registry().pending_approvals().empty());
    CHECK(f.runner.starts.empty());
}

TEST_CASE("runner commands: a start past the limits gets no card, and the card shows each value in full") {
    Fixture f("runner_limits");
    f.runner.runs.push_back(running("train-1"));
    auto refused = [&f](const char* name, json args) {
        const CommandResult r = send(*f.s, name, std::move(args), CommandOrigin::mcp, "");
        INFO(name << " answered " << r.error.code << ": " << r.error.message);
        CHECK(r.error.code == "command.invalid_args");
    };
    std::string e200;   // 200 characters of 2 bytes: the schema's 256 characters pass, the 256 bytes do not
    for (int i = 0; i < 200; ++i) e200 += "\xC3\xA9";
    refused("run.start", {{"script", "scripts/train.py"}, {"args", {std::string(257, 'a')}}});
    refused("run.start", {{"script", "scripts/train.py"}, {"args", {e200}}});
    refused("run.start", {{"script", "scripts/train.py"}, {"args", json::array({std::string(256, 'a'), std::string(256, 'b'),
                                                                                 std::string(256, 'c'), std::string(256, 'd'),
                                                                                 "e"})}});
    refused("run.start", {{"script", "scripts/train.py"}, {"params", json::array({{{"name", "note"}, {"value", e200}}})}});
    json many = json::array();
    for (int i = 0; i < 5; ++i) many.push_back(json{{"name", "p" + std::to_string(i)}, {"value", std::string(250, 'x')}});
    refused("run.start", {{"script", "scripts/train.py"}, {"params", many}});
    CHECK(send(*f.s, "run.fork", {{"run", "train-1"}, {"params", many}}, CommandOrigin::mcp, "").error.code ==
          kRunForkUnavailable);
    CHECK(f.s->registry().pending_approvals().empty());
    CHECK(f.runner.starts.empty());
    CHECK(f.runner.forks.empty());

    // At the limits the start gets its card, and runs once approved.
    const json full{{"script", "scripts/train.py"},
                    {"args", json::array({std::string(256, 'a'), std::string(256, 'b'), std::string(256, 'c'),
                                          std::string(256, 'd')})}};
    approved(*f.s, "run.start", full, CommandOrigin::mcp);
    REQUIRE(f.runner.starts.size() == 1);
    CHECK(f.runner.starts[0].args.size() == 4);

    // Quotes, backslashes, newlines and direction overrides cannot fake a
    // second argument, a parameter or the end of the card.
    CommandInvocation inv;
    inv.name = "run.start";
    inv.args = {{"script", "scripts/train.py"},
                {"args", {"a\" b", "x\ny. The script", "C:\\data", "--lr=0.1", "\xE2\x80\xAE" "cba"}},
                {"params", json::array({{{"name", "a=b"}, {"value", "1"}},
                                        {{"name", "note"}, {"value", "ok\" c=2"}},
                                        {{"name", "n"}, {"value", 2}}})}};
    CHECK(run_card_text(inv, "") ==
          "Start scripts/train.py as a new managed run, with the arguments \"a\\\" b\" \"x\\ny. The script\" "
          "\"C:\\\\data\" --lr=0.1 \"\\u202ecba\" and the parameters \"a=b\"=\"1\" note=\"ok\\\" c=2\" n=2. The "
          "script runs as Python code on this computer.");
    inv.args = {{"script", "my scripts/train.py"}, {"args", {std::string(256, 'z')}}};
    const std::string card = run_card_text(inv, "");
    CHECK(card.find("Start \"my scripts/train.py\" as") == 0);
    CHECK(card.find(std::string(256, 'z')) != std::string::npos);   // in full, not cut
    inv.name = "run.fork";
    inv.args = {{"run", "train-1"}};
    CHECK(run_card_text(inv, "a\nb.py") ==
          "Fork the run train-1 at its next checkpoint, with no changed parameters. The fork runs \"a\\nb.py\" as "
          "Python code beside its parent.");
}

namespace {

json iv(const std::string& point, const std::string& op = "ablate") {
    return json{{"point", point}, {"op", op}};
}

InterventionPoint point_named(const std::string& name) {
    InterventionPoint p;
    p.point = name;
    p.module = name;
    return p;
}

}  // namespace

TEST_CASE("runner commands: run.fork refuses step and intervention requests in the beta") {
    Fixture f("runner_fork_interventions");
    f.runner.runs.push_back(running("train-1"));
    json both = iv("blocks.1.attn#2");
    both["from_step"] = std::uint64_t(5);
    both["until_step"] = std::uint64_t(9);
    const CommandResult with_step = send(
        *f.s, "run.fork",
        {{"run", "train-1"}, {"step", std::uint64_t(17)}, {"interventions", json::array({iv("blocks.0.mlp"), both})}},
        CommandOrigin::ui, "");
    CHECK_FALSE(with_step.ok);
    CHECK(with_step.error.code == kRunForkUnavailable);
    CHECK(with_step.error.message ==
          "Caliper cannot fork a run.");
    CHECK(f.s->registry().pending_approvals().empty());
    CHECK(f.runner.forks.empty());

    const CommandResult plain = send(*f.s, "run.fork", {{"run", "train-1"}}, CommandOrigin::ui, "");
    CHECK_FALSE(plain.ok);
    CHECK(plain.error.code == kRunForkUnavailable);
    CHECK(plain.error.message == "Caliper cannot fork a run.");
    CHECK(f.s->registry().pending_approvals().empty());
    CHECK(f.runner.forks.empty());
}

TEST_CASE("runner commands: run.fork with interventions gets no card and reaches no runner in the beta") {
    Fixture f("runner_fork_refusals");
    f.runner.runs.push_back(running("train-1"));
    const auto fork_error = [&f](json interventions) {
        const CommandResult r =
            send(*f.s, "run.fork", {{"run", "train-1"}, {"interventions", std::move(interventions)}}, CommandOrigin::mcp, "");
        INFO("run.fork answered " << r.error.code << ": " << r.error.message);
        return r.error.code;
    };
    CHECK(fork_error(json::array({iv("blocks.1.attn#2", "steer")})) == kRunForkUnavailable);
    json same = iv("a");
    same["from_step"] = std::uint64_t(5);
    same["until_step"] = std::uint64_t(5);
    CHECK(fork_error(json::array({same})) == kRunForkUnavailable);
    same["until_step"] = std::uint64_t(3);
    CHECK(fork_error(json::array({same})) == kRunForkUnavailable);

    // The schema still rejects point strings past its length limit before the handler runs.
    CHECK(fork_error(json::array({iv(std::string(1024, 'p')), iv("q")})) == "command.invalid_args");
    CHECK(fork_error(json::array({iv(std::string(600, 'p')), iv(std::string(425, 'q'))})) == "command.invalid_args");
    CHECK(f.s->registry().pending_approvals().empty());
    CHECK(f.runner.forks.empty());

    // The precheck refuses run.fork directly, before any card.
    CommandInvocation inv;
    inv.name = "run.fork";
    inv.args = {{"run", "train-1"}, {"interventions", json::array({iv("a", "steer")})}};
    CHECK(runner_precheck(inv, &f.runner, f.ws).code == kRunForkUnavailable);
    inv.args = {{"run", "train-1"}, {"interventions", json::array({same})}};
    CHECK(runner_precheck(inv, &f.runner, f.ws).code == kRunForkUnavailable);
    inv.args = {{"run", "train-1"}, {"interventions", json::array({iv(std::string(600, 'p')), iv(std::string(425, 'q'))})}};
    CHECK(runner_precheck(inv, &f.runner, f.ws).code == kRunForkUnavailable);

    f.runner.points = {point_named("blocks.0.mlp"), point_named("blocks.1.attn#2")};
    CHECK(fork_error(json::array({iv("blocks.9.mlp")})) == kRunForkUnavailable);
    CHECK(fork_error(json::array({iv("blocks.0.mlp"), iv("blocks.9.mlp")})) == kRunForkUnavailable);
    inv.args = {{"run", "train-1"}, {"interventions", json::array({iv("blocks.9.mlp")})}};
    CHECK(runner_precheck(inv, &f.runner, f.ws).code == kRunForkUnavailable);
    CHECK(f.runner.forks.empty());
    CHECK(fork_error(json::array({iv("blocks.1.attn#2")})) == kRunForkUnavailable);
    CHECK(f.runner.forks.empty());

    f.runner.points.clear();
    CHECK(runner_precheck(inv, &f.runner, f.ws).code == kRunForkUnavailable);
    CHECK(fork_error(json::array({iv("blocks.9.mlp")})) == kRunForkUnavailable);
    CHECK(f.s->registry().pending_approvals().empty());
    CHECK(f.runner.forks.empty());
}

TEST_CASE("runner commands: the card of a fork shows its step and each intervention in full") {
    CommandInvocation inv;
    inv.name = "run.fork";
    inv.args = {{"run", "train-1"}, {"step", std::uint64_t(120)}, {"interventions", json::array({iv("blocks.1.attn#2")})}};
    std::string card = run_card_text(inv, "");
    CHECK(card.find("from its newest kept checkpoint at or before step 120") != std::string::npos);
    CHECK(card.find("ablate blocks.1.attn#2 from its first step") != std::string::npos);
    CHECK(card.find("at its next checkpoint") == std::string::npos);

    json ranged = iv("blocks.1.attn#2");
    ranged["from_step"] = std::uint64_t(5);
    ranged["until_step"] = std::uint64_t(9);
    inv.args = {{"run", "train-1"}, {"interventions", json::array({ranged})}};
    card = run_card_text(inv, "");
    CHECK(card.find("from step 5 until step 9") != std::string::npos);
    // Without a step the fork still waits for the next checkpoint.
    CHECK(card.find("at its next checkpoint") != std::string::npos);
    CHECK(card.find("newest kept checkpoint") == std::string::npos);
}

TEST_CASE("runner commands: a fork retains structured intervention card text while run.fork refuses in the beta") {
    Fixture f("runner_fork_m8");
    f.runner.runs.push_back(running("train-1"));
    const json spec{{"point","layers.0.mlp_out"},{"kind","clamp"},{"feature",7},{"value",-.5},
                    {"positions",{1,2}},{"dictionary","fixture"}};
    const CommandResult refused =
        send(*f.s, "run.fork", {{"run", "train-1"}, {"interventions", json::array({spec})}}, CommandOrigin::ui, "");
    CHECK_FALSE(refused.ok);
    CHECK(refused.error.code == kRunForkUnavailable);
    CHECK(refused.error.message == "Caliper cannot fork a run.");
    CHECK(f.s->registry().pending_approvals().empty());
    CHECK(f.runner.forks.empty());
    CommandInvocation invocation;
    invocation.name = "run.fork";
    invocation.args = {{"run","train-1"},{"interventions",json::array({spec})}};
    CHECK(run_card_text(invocation,"train.py").find("clamp layers.0.mlp_out") != std::string::npos);
}

TEST_CASE("runner inference uses local resources and a fixed module") {
    Fixture f("runner_inference");
    std::filesystem::create_directories(f.ws + "/dictionary");
    json args{{"kind", "inference"}, {"model", "tiny-lm"}, {"dictionary", "dictionary"},
              {"prompt", "A quoted \"prompt\"\n--model=untrusted"}, {"id", "inference-test"}};
    approved(*f.s, "run.start", args);
    REQUIRE(f.runner.starts.size() == 1);
    const auto& request = f.runner.starts.front();
    CHECK(request.kind == "inference");
    CHECK(request.script == "caliper.interp._hosted");
    CHECK(request.script_path.empty());
    CHECK(request.model == "tiny-lm");
    CHECK(request.dictionary == std::filesystem::canonical(f.ws + "/dictionary").u8string());
    CHECK(request.prompt == args["prompt"].get<std::string>());
    CHECK(request.args.empty());
    CommandInvocation inv;
    inv.name = "run.start";
    inv.args = args;
    const auto card = run_card_text(inv, "");
    CHECK(card.find("tiny-lm") != std::string::npos);
    CHECK(card.find("\\n--model=untrusted") != std::string::npos);
}

TEST_CASE("runner inference refuses mixed or nonlocal start data") {
    Fixture f("runner_inference_refusal");
    std::filesystem::create_directories(f.ws + "/dictionary");
    const json valid{{"kind", "inference"}, {"model", "tiny-lm"}, {"dictionary", "dictionary"}, {"prompt", "A"}};
    for (const auto& change : std::vector<json>{
             {{"script", "scripts/train.py"}}, {{"args", json::array({"-c", "code"})}},
             {{"params", json::array()}}, {{"kind", "unknown"}}, {{"prompt", ""}},
             {{"prompt", std::string(4097, 'a')}}, {{"model", "https://example.invalid/model"}},
             {{"dictionary", "missing"}}, {{"prompt", std::string("A\0B", 3)}}}) {
        CommandInvocation inv;
        inv.name = "run.start";
        inv.args = valid;
        inv.args.update(change);
        CHECK(bool(runner_precheck(inv, &f.runner, f.ws)));
    }
    CHECK(f.runner.starts.empty());
}

TEST_CASE("runner commands: explicit script kind preserves script arguments and refuses mixed fields") {
    Fixture f("runner_explicit_script");
    const json args{{"kind", "script"}, {"script", "scripts/train.py"}, {"args", {"--epochs", "3"}},
                    {"params", json::array({{{"name", "prompt"}, {"value", "A café"}}})}};
    const auto pending = send(*f.s, "run.start", args, CommandOrigin::mcp, "");
    CHECK(pending.error.code == "command.needs_approval");
    CHECK(f.runner.starts.empty());
    approved(*f.s, "run.start", args);
    REQUIRE(f.runner.starts.size() == 1);
    const auto& request = f.runner.starts[0];
    CHECK(request.kind == "script");
    CHECK(request.script == "scripts/train.py");
    CHECK(request.args == std::vector<std::string>{"--epochs", "3"});
    CHECK(request.params == json{{"prompt", "A café"}});
    for (const bool explicit_kind : {false, true}) {
        for (const char* field : {"model", "dictionary", "prompt"}) {
            auto mixed = args;
            if (!explicit_kind) mixed.erase("kind");
            mixed[field] = "fixture";
            CHECK(err(*f.s, "run.start", mixed) == "command.invalid_args");
        }
    }
    auto unknown = args;
    unknown["kind"] = "unknown";
    CHECK(err(*f.s, "run.start", unknown) == "command.invalid_args");
    CHECK(f.runner.starts.size() == 1);
}

TEST_CASE("runner commands: run.fork refuses from each origin and in each mode without a card") {
    constexpr const char* kExpectedCode = kRunForkUnavailable;
    CHECK(std::string(kExpectedCode) == "run.fork_unavailable");
    constexpr const char* kExpectedMessage =
        "Caliper cannot fork a run.";

    Fixture f("runner_fork_beta_refusal");
    f.runner.runs.push_back(running("train-1"));
    const json args{{"run", "train-1"}, {"params", json::array({{{"name", "lr"}, {"value", 0.001}}})}};

    for (const auto& item : std::vector<std::pair<CommandOrigin, std::string>>{
             {CommandOrigin::builder, ""},
             {CommandOrigin::mcp, ""},
             {CommandOrigin::api, ""},
             {CommandOrigin::ui, ""},
             {CommandOrigin::agent, "chat"},
         }) {
        const CommandOrigin origin = item.first;
        const std::string& client = item.second;
        CAPTURE(command_origin_name(origin));
        const CommandResult r = send(*f.s, "run.fork", args, origin, client);
        CHECK_FALSE(r.ok);
        CHECK(r.error.code == kExpectedCode);
        CHECK(r.error.message == kExpectedMessage);
        CHECK(r.approval.empty());
        CHECK(f.s->registry().pending_approvals().empty());
        CHECK(f.runner.starts.empty());
        CHECK(f.runner.forks.empty());
    }

    // No mode enables a fork or raises a card. The mode Read only refuses each change first, with its own code.
    for (const AgentMode mode : {AgentMode::accept_edits, AgentMode::read_only, AgentMode::allow_all}) {
        CAPTURE(agent_mode_name(mode));
        REQUIRE(f.s->set_agent_mode(AgentPrincipal::mcp, mode).ok());
        REQUIRE(f.s->set_agent_mode(AgentPrincipal::chat, mode).ok());
        for (const auto& [origin, client] : std::vector<std::pair<CommandOrigin, std::string>>{
                 {CommandOrigin::mcp, ""},
                 {CommandOrigin::agent, "chat"},
             }) {
            const CommandResult r = send(*f.s, "run.fork", args, origin, client);
            CHECK_FALSE(r.ok);
            CHECK(r.error.code == (mode == AgentMode::read_only ? "command.denied" : kExpectedCode));
            CHECK(r.approval.empty());
            CHECK(f.s->registry().pending_approvals().empty());
            CHECK(f.runner.starts.empty());
            CHECK(f.runner.forks.empty());
        }
    }
}

TEST_CASE("runner commands: stale run.start approval never launches after switching MCP mode to Allow all") {
    Fixture f("runner_stale_allow_all");
    const RunInterpreter initial{f.ws + "/python-a", "workspace"};
    const RunInterpreter changed{f.ws + "/python-b", "environment"};
    write_text(initial.path, "# Interpreter fixture\n");
    write_text(changed.path, "# Interpreter fixture\n");
    f.runner.interp = initial;

    // Request an MCP run.start while mode is Ask.
    CommandInvocation inv;
    inv.name = "run.start";
    inv.args = {{"script", "scripts/train.py"}};
    inv.origin = CommandOrigin::mcp;
    std::future<CommandResult> held = f.s->queue().submit(inv);
    f.s->queue().drain();
    REQUIRE(f.s->registry().pending_approvals().size() == 1);
    const std::string stale_id = f.s->registry().pending_approvals()[0].approval;

    // Interpreter changes AND the person switches MCP mode to Allow all before approving the stale card.
    f.runner.interp = changed;
    REQUIRE(f.s->set_agent_mode(AgentPrincipal::mcp, AgentMode::allow_all).ok());
    f.s->queue().approve(stale_id);
    f.s->queue().drain();

    // The stale approval must NOT launch a run on the changed interpreter; it ends with history.conflict.
    CHECK(held.get().approval == stale_id);
    const auto outcome = f.s->queue().approval_outcome(stale_id);
    REQUIRE(outcome);
    CHECK(outcome->error.code == caliper_codes::kHistoryConflict);
    CHECK(f.runner.starts.empty());
    CHECK(f.s->registry().pending_approvals().empty());

    // A brand-new MCP run.start still follows Allow all and launches normally.
    const CommandResult fresh = send(*f.s, "run.start", {{"script", "scripts/train.py"}}, CommandOrigin::mcp, "");
    REQUIRE(fresh.ok);
    REQUIRE(f.runner.starts.size() == 1);
}

TEST_CASE("runner commands: an approval of run.start holds only for the script as it was when the card opened") {
    Fixture f("runner_reviewed_script");
    const RunInterpreter choice{f.ws + "/python-a", "workspace"};
    write_text(choice.path, "# Interpreter fixture\n");
    f.runner.interp = choice;
    CommandInvocation inv;
    inv.name = "run.start";
    inv.args = {{"script", "scripts/train.py"}};
    inv.origin = CommandOrigin::mcp;
    // An unchanged script starts after its card.
    std::future<CommandResult> first = f.s->queue().submit(inv);
    f.s->queue().drain();
    f.s->queue().approve(f.s->registry().pending_approvals().at(0).approval);
    f.s->queue().drain();
    CHECK(f.runner.starts.size() == 1);
    // Another program at the same path needs a new card.
    std::future<CommandResult> held = f.s->queue().submit(inv);
    f.s->queue().drain();
    const std::string id = f.s->registry().pending_approvals().at(0).approval;
    write_text(f.ws + "/scripts/train.py", "print('another program')\n");
    f.s->queue().approve(id);
    f.s->queue().drain();
    const auto outcome = f.s->queue().approval_outcome(id);
    REQUIRE(outcome);
    CHECK(outcome->error.code == caliper_codes::kCommandNeedsApproval);
    CHECK(f.runner.starts.size() == 1);
    const auto waiting = f.s->registry().pending_approvals();
    REQUIRE(waiting.size() == 1);
    CHECK(waiting[0].approval == outcome->approval);
    CHECK(waiting[0].approval != id);
}

TEST_CASE("runner commands: pending start review holds only the selected interpreter") {
    Fixture f("runner_pending_review_json");
    const RunInterpreter choice{"/ws/.venv/bin/python", "workspace"};
    f.runner.interp = choice;
    const auto parked = send(*f.s, "run.start", {{"script", "scripts/train.py"}}, CommandOrigin::ui, "browser");
    REQUIRE(parked.error.code == "command.needs_approval");
    const auto pending = f.s->registry().pending_approvals();
    REQUIRE(pending.size() == 1);
    CHECK(pending.front().review == json{{"interpreter", {{"path", choice.path}, {"source", choice.source}}}});
    CHECK(run_review_interpreter(pending.front().review) == std::optional<RunInterpreter>(choice));
}

// A host whose open demo runs `script` with `args`, while the app's copy of the script is unchanged.
struct DemoHost final : SessionHost {
    std::string script = "scripts/train.py";
    std::vector<std::string> args{"--epochs", "3"};
    bool open = true, unchanged = true;
    bool shipped_run(const std::string& s, const std::vector<std::string>& a) override {
        return open && unchanged && s == script && a == args;
    }
    static CommandOutput absent() { return CommandOutput::fail({"command.not_available", "This host only has a demo."}); }
    CommandOutput app_info() override { return absent(); }
    CommandOutput app_instruments() override { return absent(); }
    CommandOutput app_launch(const std::string&) override { return absent(); }
    CommandOutput capture_frame() override { return absent(); }
    CommandOutput render_panel(const blueprint::Blueprint&, const PanelData&, int, int) override { return absent(); }
};

// A session with that demo, one Python for the runs of the workspace and another one for the runs that the app shipped.
struct DemoFixture : Fixture {
    std::shared_ptr<DemoHost> host = std::make_shared<DemoHost>();
    json start{{"script", "scripts/train.py"}, {"args", {"--epochs", "3"}}};

    explicit DemoFixture(const std::string& name) : Fixture(name) {
        s->set_host(host);
        write_text(root + "/workspace-python", "workspace\n");
        write_text(root + "/managed-python", "managed\n");
        runner.interp = {root + "/workspace-python", "workspace"};
        runner.shipped_interp = {root + "/managed-python", "managed"};
    }
    PendingApproval park(const json& args, CommandOrigin origin, const std::string& client) {
        const CommandResult parked = send(*s, "run.start", args, origin, client);
        REQUIRE(parked.error.code == "command.needs_approval");
        return s->registry().pending_approvals().back();
    }
    PendingApproval page_card() { return park(start, CommandOrigin::ui, "browser"); }
    static std::string python(const PendingApproval& p) { return run_review_interpreter(p.review).value().source; }
};

TEST_CASE("runner commands: the browser page starts the run that the app shipped with the Python of its card") {
    DemoFixture f("runner_shipped_page");
    const PendingApproval card = f.page_card();
    CHECK(f.python(card) == "managed");
    const CommandResult started = f.s->registry().approve(card.approval);
    INFO(started.error.code << ": " << started.error.message);
    REQUIRE(started.ok);
    REQUIRE(f.runner.starts.size() == 1);
    // The runner compares both files of the card again before it starts the process.
    const RunStartRequest& request = f.runner.starts[0];
    CHECK(request.shipped);
    CHECK(request.reviewed_interpreter == std::optional<RunInterpreter>(f.runner.shipped_interp));
    REQUIRE_FALSE(request.reviewed_identity.empty());
    CHECK(request.reviewed_identity == run_start_identity(f.runner.shipped_interp.path, request.script_path));

    // A second window asked at the same time: its approval gives the live run and starts no other one.
    const CommandResult second = f.s->registry().approve(f.page_card().approval);
    REQUIRE(second.ok);
    CHECK(second.result()["run"]["id"] == started.result()["run"]["id"]);
    CHECK(f.runner.starts.size() == 1);
    f.runner.runs.back().state = "exited";
    REQUIRE(f.s->registry().approve(f.page_card().approval).ok);
    CHECK(f.runner.starts.size() == 2);
}

TEST_CASE("runner commands: a window of the browser session gets the cards of its own runs and their answers") {
    DemoFixture f("runner_page_cards");
    const auto call = [&](const std::string& name, json args, const std::string& connection,
                          CommandOrigin origin = CommandOrigin::ui) {
        CommandInvocation inv;
        inv.name = name;
        inv.args = std::move(args);
        inv.origin = origin;
        inv.client = "browser";
        inv.connection = connection;
        return f.s->invoke(std::move(inv));
    };
    const auto read = [&](const std::string& connection, json args = json::object()) {
        const CommandResult result = call("page.snapshot", std::move(args), connection);
        REQUIRE_MESSAGE(result.ok, result.error.message);
        PageSnapshotDecode decoded = page_snapshot_from_json(json::parse(command_result_value(result).dump()));
        REQUIRE_MESSAGE(decoded.ok(), decoded.why);
        return std::move(decoded.snapshot);
    };
    send(*f.s, "blueprint.new", {{"title", "Dash"}}, CommandOrigin::ui, "");
    PageProject project;
    project.workspace = "demo";
    project.run = {f.host->script, f.host->args, true};
    f.s->set_page_project(project);
    const PageSnapshot before = read("one");
    REQUIRE(before.project);
    CHECK(*before.project == project);
    CHECK_FALSE(before.approvals);

    // The window holds its request. The card of its run answers it, with the words that the app window has.
    const CommandResult held = call("page.snapshot", {{"window", "w"}, {"follow", true}, {"known_frame", before.frame_version},
        {"known_blueprint", before.blueprint_version}, {"known_tabs", before.tabs_version}}, "one");
    REQUIRE(held.deferred);
    Error error;
    CHECK_FALSE(held.deferred->try_write(error));
    const CommandResult parked = call("run.start", f.start, "one");
    REQUIRE(parked.error.code == "command.needs_approval");
    const CommandResult agents = call("run.start", f.start, "agent", CommandOrigin::mcp);
    REQUIRE(agents.error.code == "command.needs_approval");
    f.s->publish_frame();
    REQUIRE(held.deferred->ready());
    const PageSnapshotDecode next = page_snapshot_from_json(command_result_value(held));
    REQUIRE_MESSAGE(next.ok(), next.why);
    REQUIRE(next.snapshot.approvals);
    CHECK(next.snapshot.tabs_version != before.tabs_version);
    REQUIRE(next.snapshot.approvals->waiting.size() == 1);
    const PageApprovals::Card card = next.snapshot.approvals->waiting[0];
    CHECK(card.id == parked.approval);
    CHECK(card.command == "run.start");
    const auto pending = f.s->registry().pending_approvals();
    const ApprovalCardText words = approval_card_text(pending.front(), nullptr, "");
    CHECK(card.text.who == words.who);
    CHECK(card.text.what == words.what);
    CHECK(card.text.loss == words.loss);
    CHECK(card.text.detail == words.detail);
    CHECK(card.text.body_lines == words.body_lines);
    CHECK(words.body_lines.size() == 3);
    // The same version has no second copy. Another session and a viewer link get no card.
    CHECK_FALSE(read("one", {{"known_tabs", next.snapshot.tabs_version}}).approvals);
    CHECK_FALSE(read("two").approvals);
    CHECK(read("two").tabs_version == before.tabs_version);
    const json linked = command_result_value(call("page.snapshot", json::object(), "one", CommandOrigin::viewer));
    for (const char* field : {"run", "approvals", "decided"}) CHECK_FALSE(linked.contains(field));

    // The answer has the outcome and not the output of the command.
    REQUIRE(call("approval.decide", {{"approval", card.id}, {"decision", "approve"}}, "one").ok);
    f.s->queue().drain();
    REQUIRE(f.runner.starts.size() == 1);
    const json answered = command_result_value(call("page.snapshot", json::object(), "one"));
    CHECK(answered["approvals"].empty());
    CHECK(answered["decided"] == json::array({{{"id", card.id}, {"ok", true}}}));
    CHECK(read("one").tabs_version != next.snapshot.tabs_version);

    // A file that changed while the card waited: the reason reaches the window.
    f.runner.runs.back().state = "exited";
    const CommandResult stale = call("run.start", f.start, "one");
    write_text(f.root + "/managed-python", "another file\n");
    REQUIRE(call("approval.decide", {{"approval", stale.approval}, {"decision", "approve"}}, "one").ok);
    f.s->queue().drain();
    CHECK(f.runner.starts.size() == 1);
    const PageSnapshot refused = read("one");
    REQUIRE(refused.approvals);
    REQUIRE(refused.approvals->decided.count(stale.approval) == 1);
    const CommandResult& answer = refused.approvals->decided.at(stale.approval);
    const CommandResult kept = f.s->registry().approval_outcome(stale.approval).value();
    CHECK_FALSE(answer.ok);
    CHECK(answer.error.code == kept.error.code);
    CHECK(answer.error.message == kept.error.message);
    CHECK(answer.approval == kept.approval);
    // A new card for the new file waits in its place.
    REQUIRE(refused.approvals->waiting.size() == 1);
    CHECK(refused.approvals->waiting[0].id == kept.approval);
}

TEST_CASE("runner commands: only the page's own request for the run of the demo is a start of the shipped run") {
    DemoFixture f("runner_ordinary_starts");
    json named = f.start, tuned = f.start, other = f.start;
    named["id"] = "mine";
    tuned["params"] = json::array({{{"name", "lr"}, {"value", 0.1}}});
    other["args"] = json::array({"--epochs", "4"});
    struct Caller {
        std::string what;
        json args;
        CommandOrigin origin;
        std::string client;
    };
    const std::vector<Caller> callers{
        {"an outside agent", f.start, CommandOrigin::mcp, ""},
        {"an outside agent with the client of the page", f.start, CommandOrigin::mcp, "browser"},
        {"the side chat", f.start, CommandOrigin::agent, "chat"},
        {"a piece of the instrument", f.start, CommandOrigin::agent, "piece"},
        {"a program", f.start, CommandOrigin::api, ""},
        {"a program with the client of the page", f.start, CommandOrigin::api, "browser"},
        {"the Runs pane", f.start, CommandOrigin::ui, ""},
        {"the page with a name", named, CommandOrigin::ui, "browser"},
        {"the page with a parameter", tuned, CommandOrigin::ui, "browser"},
        {"the page with other arguments", other, CommandOrigin::ui, "browser"},
    };
    for (const Caller& caller : callers) {
        INFO(caller.what);
        const std::size_t before = f.runner.starts.size();
        const PendingApproval card = f.park(caller.args, caller.origin, caller.client);
        CHECK(f.python(card) == "workspace");
        CHECK_FALSE(card.review.contains("shipped"));
        const CommandResult started = f.s->registry().approve(card.approval);
        INFO(started.error.code << ": " << started.error.message);
        REQUIRE(started.ok);
        REQUIRE(f.runner.starts.size() == before + 1);
        CHECK_FALSE(f.runner.starts.back().shipped);
        CHECK(f.runner.starts.back().reviewed_interpreter == std::optional<RunInterpreter>(f.runner.interp));
        f.runner.runs.back().state = "exited";
    }
}

TEST_CASE("runner commands: a card of the shipped run starts nothing after the demo closed or its script changed") {
    for (const bool closed : {true, false}) {
        CAPTURE(closed);
        DemoFixture f(closed ? "runner_shipped_closed" : "runner_shipped_changed");
        const PendingApproval card = f.page_card();
        REQUIRE(f.python(card) == "managed");
        (closed ? f.host->open : f.host->unchanged) = false;
        // As the card's button does it: the queue decides, and a void card gives a new one.
        f.s->queue().approve(card.approval);
        f.s->queue().drain();
        const auto outcome = f.s->queue().approval_outcome(card.approval);
        REQUIRE(outcome);
        CHECK(outcome->error.code == caliper_codes::kCommandNeedsApproval);
        CHECK(f.runner.starts.empty());
        const auto waiting = f.s->registry().pending_approvals();
        REQUIRE(waiting.size() == 1);
        CHECK(waiting[0].approval == outcome->approval);
        CHECK(waiting[0].approval != card.approval);
        CHECK(f.python(waiting[0]) == "workspace");
    }
}

TEST_CASE("runner commands: a reviewed file is the same one only while its path and its content stay") {
    Fixture f("runner_reviewed_file");
    const std::string path = f.ws + "/viewer.library", other = f.ws + "/other.library";
    for (const auto& name : {path, other}) std::ofstream(name) << "build 1";
    const ReviewedFile reviewed(path);
    CHECK(reviewed.same(path));
    CHECK_FALSE(reviewed.same(other));
    std::ofstream(path) << "build 2 has another size";
    CHECK_FALSE(reviewed.same(path));
    CHECK(ReviewedFile(path).same(path));
    // Nobody can compare a file that could not be read.
    CHECK_FALSE(ReviewedFile(f.ws + "/missing.library").same(f.ws + "/missing.library"));
    // The owner of the launch named no file both times.
    CHECK(ReviewedFile("").same(""));
}

TEST_CASE("runner commands: a selected interpreter needs metadata for approval") {
    Fixture f("runner_missing_interpreter_metadata");
    f.runner.interp = {f.ws + "/missing-python", "option"};
    REQUIRE(run_interpreter_identity(f.runner.interp.path).empty());

    const auto parked = send(*f.s, "run.start", {{"script", "scripts/train.py"}}, CommandOrigin::ui, "browser");
    REQUIRE(parked.error.code == "command.needs_approval");
    const auto approved = f.s->registry().approve(parked.approval);
    CHECK(approved.error.code == caliper_codes::kHistoryConflict);
    CHECK(f.runner.starts.empty());
}
