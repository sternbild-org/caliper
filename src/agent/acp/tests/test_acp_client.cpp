// AcpClient against caliper_acp_stub_agent, one test per script and per way
// of misbehaving. POSIX only.
#include <agent/acp/acp_client.h>

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <future>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "../../../../tests/support/platform/test_proc_posix.h"

using namespace caliper_builder::acp;
using caliper_builder::Error;
using nlohmann::json;

namespace {

const std::string kStub = CALIPER_ACP_STUB_AGENT;
const std::string kChild = CALIPER_ACP_TEST_CHILD;

std::string workspace() {
    std::filesystem::path p = std::filesystem::path(CALIPER_BUILDER_TEST_TMP) / "acp-workspace";
    std::filesystem::create_directories(p);
    return std::filesystem::canonical(p).string();
}

AcpClientOptions stub_options(std::vector<std::string> extra = {}) {
    AcpClientOptions o;
    o.agent_argv = {kStub};
    o.agent_argv.insert(o.agent_argv.end(), extra.begin(), extra.end());
    o.agent_cwd = workspace();
    o.request_timeout_ms = 5000;
    o.kill_grace_ms = 1000;
    return o;
}

void open_session(AcpClient& c, std::vector<McpServer> servers = {}) {
    AgentInfo info;
    Error e = c.start(&info);
    REQUIRE_MESSAGE(e.ok(), e.code << ": " << e.message);
    e = c.new_session(workspace(), servers);
    REQUIRE_MESSAGE(e.ok(), e.code << ": " << e.message);
}

// Collects events until the turn ends (or the agent exits), answering each
// permission request with `answer`, which may return "" to leave it open.
std::vector<AcpEvent> run_turn(AcpClient& c, std::function<std::string(const AcpEvent&)> answer = nullptr,
                               bool release_stall = false) {
    std::vector<AcpEvent> out;
    AcpEvent ev;
    while (c.wait(&ev, -1)) {
        out.push_back(ev);
        if (release_stall && ev.kind == AcpEventKind::stalled) REQUIRE(c.cancel().ok());
        if (ev.kind == AcpEventKind::permission_request && answer) {
            const std::string option = answer(ev);
            if (!option.empty()) CHECK(c.respond_permission(ev.permission_id, option).ok());
        }
        if (ev.kind == AcpEventKind::turn_ended || ev.kind == AcpEventKind::agent_exited) break;
    }
    return out;
}

std::string message_text(const std::vector<AcpEvent>& events) {
    std::string s;
    for (const auto& e : events)
        if (e.kind == AcpEventKind::agent_message_chunk) s += e.text;
    return s;
}

int count(const std::vector<AcpEvent>& events, AcpEventKind kind) {
    int n = 0;
    for (const auto& e : events) n += e.kind == kind;
    return n;
}

int count_faults(const std::vector<AcpEvent>& events, const std::string& code) {
    int n = 0;
    for (const auto& e : events) n += e.kind == AcpEventKind::protocol_fault && e.error.code == code;
    return n;
}

const AcpEvent* find(const std::vector<AcpEvent>& events, AcpEventKind kind) {
    for (const auto& e : events)
        if (e.kind == kind) return &e;
    return nullptr;
}

}  // namespace

TEST_CASE("initialize negotiates version 1 and reads the agent's description") {
    AcpClient c(stub_options());
    AgentInfo info;
    REQUIRE(c.start(&info).ok());
    CHECK(info.protocol_version == 1);
    CHECK(info.name == "caliper-acp-stub");
    CHECK(info.title == "Caliper ACP stub agent");
    CHECK_FALSE(info.load_session);
    CHECK_FALSE(info.mcp_http);
    REQUIRE(info.auth_methods.is_array());
    CHECK(info.auth_methods.size() == 1);
    CHECK(c.agent().name == "caliper-acp-stub");
    CHECK(c.start().code == "acp.already_started");
    c.shutdown();
    CHECK_FALSE(c.agent_running());
}

TEST_CASE("the client declines the file-system and terminal capabilities") {
    AcpClient c(stub_options());
    open_session(c);
    REQUIRE(c.prompt("caps").ok());
    auto events = run_turn(c);
    json caps = json::parse(message_text(events));
    CHECK(caps["protocolVersion"] == 1);
    CHECK(caps["clientCapabilities"]["fs"]["readTextFile"] == false);
    CHECK(caps["clientCapabilities"]["fs"]["writeTextFile"] == false);
    CHECK(caps["clientCapabilities"]["terminal"] == false);
    CHECK(caps["clientInfo"]["name"] == "caliper");
    CHECK(caps["clientInfo"].contains("version"));
}

TEST_CASE("an agent that calls a declined method gets method-not-found") {
    AcpClient c(stub_options());
    open_session(c);
    REQUIRE(c.prompt("probe").ok());
    auto events = run_turn(c);
    json codes = json::parse(message_text(events));
    CHECK(codes["fs/read_text_file"] == -32601);
    CHECK(codes["terminal/create"] == -32601);
    CHECK(count_faults(events, "acp.declined_method") == 2);
    REQUIRE(find(events, AcpEventKind::turn_ended));
    CHECK(find(events, AcpEventKind::turn_ended)->stop_reason == "end_turn");
}

TEST_CASE("session/new hands the agent its folder and the MCP servers") {
    AcpClient c(stub_options());
    McpServer caliper;
    caliper.name = "caliper";
    caliper.command = kChild;
    caliper.args = {"hang", "--api-file", "a file.json"};
    caliper.env = {{"CALIPER_DATA_DIR", "/data"}};
    McpServer shell;
    shell.name = "other";
    shell.command = "sh";  // resolved on PATH to an absolute path
    open_session(c, {caliper, shell});
    CHECK(c.session_id() == "stub-session-1");

    REQUIRE(c.prompt("mcp").ok());
    auto events = run_turn(c);
    json report = json::parse(message_text(events));
    CHECK(report["cwd"] == workspace());
    REQUIRE(report["mcpServers"].size() == 2);
    const json& s0 = report["mcpServers"][0];
    CHECK(s0["name"] == "caliper");
    CHECK(s0["command"] == kChild);
    CHECK(s0["args"] == json::array({"hang", "--api-file", "a file.json"}));
    CHECK(s0["env"] == json::array({{{"name", "CALIPER_DATA_DIR"}, {"value", "/data"}}}));
    const json& s1 = report["mcpServers"][1];
    CHECK(s1["command"].get<std::string>().front() == '/');
    CHECK(s1["env"] == json::array());
    CHECK(report["_meta"].is_null());  // no _meta given, none sent
}

TEST_CASE("session/new passes the widget session's _meta through unchanged and bounds it") {
    const json meta = {{"caliper",
                        {{"widget",
                          {{"target", {{"kind", "panel"}, {"panel", "curves"}}},
                           {"scope", {"blueprint.get", "panel.patch", "layout.place"}},
                           {"preview", "widget-7f3a"},
                           {"note", "caf\u00e9 \u2713"},
                           {"ratio", 0.25},
                           {"empty", json::object()}}}}}};
    AcpClient c(stub_options());
    REQUIRE(c.start().ok());
    // Refused before anything is sent: not an object, too large, too deep, too many values.
    CHECK(c.new_session(workspace(), {}, nullptr, json::array({1})).code == "acp.bad_argument");
    CHECK(c.new_session(workspace(), {}, nullptr, json{{"big", std::string(kMaxSessionMetaBytes, 'x')}}).where ==
          "_meta");
    json deep = json::object();
    json* at = &deep;
    for (int i = 0; i < kMaxSessionMetaDepth; ++i) at = &((*at)["d"] = json::object());
    CHECK(c.new_session(workspace(), {}, nullptr, deep).code == "acp.bad_argument");
    CHECK(c.new_session(workspace(), {}, nullptr, json{{"many", json(std::vector<int>(kMaxSessionMetaValues, 1))}})
              .code == "acp.bad_argument");
    CHECK(c.session_id().empty());

    SessionInfo info;
    Error e = c.new_session(workspace(), {}, &info, meta);
    REQUIRE_MESSAGE(e.ok(), e.code << ": " << e.message);
    CHECK(info.meta == json{{"echo", meta}});
    REQUIRE(c.prompt("mcp").ok());
    const json report = json::parse(message_text(run_turn(c)));
    CHECK(report["_meta"] == meta);
}

TEST_CASE("session/new refuses bad folders and servers") {
    AcpClient c(stub_options());
    REQUIRE(c.start().ok());
    CHECK(c.new_session("relative/path", {}).code == "acp.bad_argument");
    CHECK(c.new_session(workspace() + "/does-not-exist", {}).code == "acp.bad_argument");
    McpServer a;
    a.name = "x";
    a.command = kChild;
    CHECK(c.new_session(workspace(), {a, a}).code == "acp.bad_argument");
    McpServer missing;
    missing.name = "m";
    missing.command = "caliper-no-such-mcp-server";
    CHECK(c.new_session(workspace(), {missing}).code == "acp.bad_argument");
    McpServer nameless;
    nameless.command = kChild;
    CHECK(c.new_session(workspace(), {nameless}).code == "acp.bad_argument");
    CHECK(c.prompt("hello").code == "acp.no_session");
}

TEST_CASE("a turn streams every kind of update") {
    AcpClient c(stub_options());
    open_session(c);
    REQUIRE(c.prompt("hello").ok());
    auto events = run_turn(c);
    CHECK(message_text(events) == "Hi, world.");
    const AcpEvent* thought = find(events, AcpEventKind::agent_thought_chunk);
    REQUIRE(thought);
    CHECK(thought->text == "Thinking about hello.");
    const AcpEvent* plan = find(events, AcpEventKind::plan);
    REQUIRE(plan);
    REQUIRE(plan->plan.size() == 2);
    CHECK(plan->plan[0].content == "Say hello");
    CHECK(plan->plan[0].priority == "high");
    CHECK(plan->plan[0].status == "in_progress");
    const AcpEvent* cmds = find(events, AcpEventKind::available_commands);
    REQUIRE(cmds);
    REQUIRE(cmds->commands.size() == 2);
    CHECK(cmds->commands[0].name == "blueprint");
    CHECK(cmds->commands[0].hint == "instrument id");
    const AcpEvent* mode = find(events, AcpEventKind::current_mode);
    REQUIRE(mode);
    CHECK(mode->mode_id == "plan");
    const AcpEvent* other = find(events, AcpEventKind::other_update);
    REQUIRE(other);
    CHECK(other->update_kind == "future_update_kind");
    CHECK(other->raw["value"] == 1);
    const AcpEvent* end = find(events, AcpEventKind::turn_ended);
    REQUIRE(end);
    CHECK(end->stop_reason == "end_turn");
    CHECK(end->error.ok());
    CHECK_FALSE(c.turn_active());

    // The session goes on.
    REQUIRE(c.prompt("echo me").ok());
    CHECK(message_text(run_turn(c)) == "You said: echo me");
}

TEST_CASE("a tool call's Caliper command comes from its _meta, when the agent names one") {
    AcpClient c(stub_options());
    open_session(c);
    REQUIRE(c.prompt("command").ok());
    const auto events = run_turn(c);
    std::vector<const AcpEvent*> calls;
    for (const auto& e : events)
        if (e.kind == AcpEventKind::tool_call || e.kind == AcpEventKind::tool_call_update) calls.push_back(&e);
    REQUIRE(calls.size() == 3);
    CHECK(calls[0]->tool_call.id == "call_c");
    CHECK(calls[0]->tool_call.caliper_command == "catalog.list");
    CHECK(event_to_json(*calls[0])["tool_call"]["caliper_command"] == "catalog.list");
    CHECK(calls[1]->tool_call.caliper_command.empty());   // an update without _meta names none
    CHECK(calls[2]->tool_call.caliper_command.empty());   // not a string
    CHECK(count(events, AcpEventKind::protocol_fault) == 0);
}

TEST_CASE("a proposed edit arrives as a diff and waits for permission") {
    AcpClient c(stub_options());
    open_session(c);
    REQUIRE(c.prompt("edit").ok());
    std::vector<PermissionOption> offered;
    auto events = run_turn(c, [&](const AcpEvent& ev) {
        offered = ev.options;
        CHECK(ev.tool_call.id == "call_1");
        // The stub holds the turn open until the permission reply arrives.
        CHECK(c.turn_active());
        CHECK(c.prompt("again").code == "acp.turn_active");
        CHECK(c.respond_permission(ev.permission_id + 100, "allow").code == "acp.unknown_permission");
        CHECK(c.respond_permission(ev.permission_id, "no-such-option").code == "acp.unknown_option");
        return std::string("allow");
    });
    const AcpEvent* call = find(events, AcpEventKind::tool_call);
    REQUIRE(call);
    CHECK(call->tool_call.kind == "edit");
    CHECK(call->tool_call.status == "pending");
    REQUIRE(call->tool_call.content.size() == 1);
    const ToolCallContent& diff = call->tool_call.content[0];
    CHECK(diff.type == "diff");
    CHECK(diff.path == workspace() + "/demo.blueprint.toml");
    CHECK(diff.has_old_text);
    CHECK(diff.old_text == "title = \"Old\"\n");
    CHECK(diff.new_text == "title = \"New\"\n");
    REQUIRE(call->tool_call.locations.size() == 1);
    CHECK(call->tool_call.locations[0].line == 1);
    CHECK(call->tool_call.raw_input["file"] == "demo.blueprint.toml");
    REQUIRE(offered.size() == 3);
    CHECK(offered[0].kind == "allow_once");
    CHECK(offered[2].kind == "reject_once");

    int completed = 0;
    for (const auto& e : events)
        if (e.kind == AcpEventKind::tool_call_update && e.tool_call.has_status && e.tool_call.status == "completed") {
            ++completed;
            REQUIRE(e.tool_call.content.size() == 1);
            CHECK(e.tool_call.content[0].text == "Applied.");
            CHECK_FALSE(e.tool_call.has_title);
        }
    CHECK(completed == 1);
    CHECK(message_text(events) == "Applied the change.");
    const AcpEvent* end = find(events, AcpEventKind::turn_ended);
    REQUIRE(end);
    CHECK(end->stop_reason == "end_turn");
    CHECK_FALSE(c.turn_active());
    // An answered request cannot be answered twice.
    CHECK(c.respond_permission(1, "allow").code == "acp.unknown_permission");
    // Once the held turn ends, the session accepts the next prompt.
    REQUIRE(c.prompt("after edit").ok());
    CHECK(message_text(run_turn(c)) == "You said: after edit");
    CHECK_FALSE(c.turn_active());
}

TEST_CASE("a refused edit leaves the file alone") {
    AcpClient c(stub_options());
    open_session(c);
    REQUIRE(c.prompt("edit").ok());
    auto events = run_turn(c, [](const AcpEvent&) { return std::string("reject"); });
    CHECK(message_text(events) == "Left the blueprint unchanged.");
    bool failed = false;
    for (const auto& e : events)
        failed |= e.kind == AcpEventKind::tool_call_update && e.tool_call.status == "failed";
    CHECK(failed);
    CHECK(find(events, AcpEventKind::turn_ended)->stop_reason == "end_turn");
}

TEST_CASE("cancelling answers an open permission request as cancelled") {
    AcpClient c(stub_options());
    open_session(c);
    REQUIRE(c.prompt("edit").ok());
    auto events = run_turn(c, [&](const AcpEvent&) {
        CHECK(c.cancel().ok());
        return std::string();
    });
    CHECK(count(events, AcpEventKind::permission_withdrawn) == 1);
    const AcpEvent* end = find(events, AcpEventKind::turn_ended);
    REQUIRE(end);
    CHECK(end->stop_reason == "cancelled");
    CHECK(end->error.ok());
    CHECK(c.cancel().code == "acp.no_turn");
}

TEST_CASE("cancelling a streaming turn ends it with the cancelled stop reason") {
    AcpClient c(stub_options());
    open_session(c);
    REQUIRE(c.prompt("slow").ok());
    std::vector<AcpEvent> events;
    bool cancelled = false;
    AcpEvent ev;
    while (c.wait(&ev, -1)) {
        events.push_back(ev);
        if (!cancelled && count(events, AcpEventKind::agent_message_chunk) >= 3) {
            REQUIRE(c.cancel().ok());
            cancelled = true;
        }
        if (ev.kind == AcpEventKind::turn_ended || ev.kind == AcpEventKind::agent_exited) break;
    }
    const AcpEvent* end = find(events, AcpEventKind::turn_ended);
    REQUIRE(end);
    CHECK(end->stop_reason == "cancelled");
    CHECK(message_text(events).find("Stopped.") != std::string::npos);
}

TEST_CASE("an agent may withdraw its own permission request") {
    AcpClient c(stub_options());
    open_session(c);
    REQUIRE(c.prompt("withdraw").ok());
    auto events = run_turn(c);  // never answers the request itself
    CHECK(count(events, AcpEventKind::permission_request) == 1);
    CHECK(count(events, AcpEventKind::permission_withdrawn) == 1);
    CHECK(message_text(events) == "withdrawn: cancelled");
    CHECK(find(events, AcpEventKind::turn_ended)->stop_reason == "end_turn");
}

TEST_CASE("malformed lines are reported and the turn goes on") {
    AcpClient c(stub_options());
    open_session(c);
    REQUIRE(c.prompt("malformed").ok());
    auto events = run_turn(c);
    CHECK(count_faults(events, "rpc.parse_error") == 2);
    CHECK(count_faults(events, "rpc.invalid_message") == 3);
    CHECK(count_faults(events, "rpc.unknown_response") == 1);
    CHECK(count_faults(events, "rpc.too_deep") == 1);
    CHECK(count_faults(events, "acp.bad_update") == 3);
    CHECK(message_text(events) == "Still here.");
    CHECK(find(events, AcpEventKind::turn_ended)->stop_reason == "end_turn");
}

TEST_CASE("an oversized message is dropped and the turn goes on") {
    AcpClientOptions o = stub_options();
    o.max_message_bytes = 64 * 1024;
    AcpClient c(o);
    open_session(c);
    REQUIRE(c.prompt("oversize 300000").ok());
    auto events = run_turn(c);
    CHECK(count_faults(events, "rpc.message_too_large") == 1);
    CHECK(message_text(events) == "After.");
    CHECK(find(events, AcpEventKind::turn_ended)->stop_reason == "end_turn");
}

TEST_CASE("an agent that ignores the cancel gets a synthetic end of turn") {
    AcpClientOptions o = stub_options();
    o.cancel_timeout_ms = 300;
    AcpClient c(o);
    open_session(c);
    REQUIRE(c.prompt("hang").ok());
    AcpEvent ready;
    while (c.wait(&ready, -1) && ready.kind != AcpEventKind::agent_message_chunk)
        REQUIRE(ready.kind != AcpEventKind::agent_exited);
    REQUIRE(ready.text == "Ready.");
    REQUIRE(c.cancel().ok());
    CHECK(c.cancel().ok());  // a second cancel is harmless
    auto events = run_turn(c);
    const AcpEvent* end = find(events, AcpEventKind::turn_ended);
    REQUIRE(end);
    CHECK(end->stop_reason == "cancelled");
    CHECK(end->error.code == "acp.cancel_unanswered");
    CHECK_FALSE(c.turn_active());
}

TEST_CASE("a frozen agent is killed after the grace period") {
    AcpClientOptions o = stub_options();
    o.kill_grace_ms = 300;
    AcpClient c(o);
    open_session(c);
    REQUIRE(c.prompt("freeze").ok());
    AcpEvent ready;
    while (c.wait(&ready, -1) && ready.kind != AcpEventKind::agent_message_chunk)
        REQUIRE(ready.kind != AcpEventKind::agent_exited);
    REQUIRE(ready.text == "Ready.");
    c.shutdown();
    CHECK_FALSE(c.agent_running());
    CHECK(c.prompt("hello").code == "acp.agent_exited");
}

TEST_CASE("a silent turn is reported as stalled") {
    AcpClientOptions o = stub_options();
    o.stall_timeout_ms = 300;
    AcpClient c(o);
    open_session(c);
    REQUIRE(c.prompt("stall").ok());
    auto events = run_turn(c, nullptr, true);
    CHECK(count(events, AcpEventKind::stalled) == 1);
    CHECK(message_text(events) == "Back.");
    CHECK(find(events, AcpEventKind::turn_ended)->stop_reason == "end_turn");
}

TEST_CASE("an agent that exits in the middle of a turn is reported") {
    AcpClient c(stub_options());
    open_session(c);
    REQUIRE(c.prompt("crash").ok());
    std::vector<AcpEvent> events = run_turn(c);
    // The turn ends first; the exit follows.
    AcpEvent ev;
    while (!find(events, AcpEventKind::agent_exited) && c.wait(&ev, -1)) {
        events.push_back(ev);
        if (ev.kind == AcpEventKind::agent_exited) break;
    }
    CHECK(message_text(events) == "About to exit.");
    const AcpEvent* end = find(events, AcpEventKind::turn_ended);
    REQUIRE(end);
    CHECK(end->error.code == "acp.agent_exited");
    const AcpEvent* exited = find(events, AcpEventKind::agent_exited);
    REQUIRE(exited);
    REQUIRE(exited->has_exit_status);
    CHECK(exited->exit_status.exited);
    CHECK(exited->exit_status.code == 3);
    CHECK_FALSE(c.agent_running());
    CHECK(c.prompt("hello").code == "acp.agent_exited");
}

namespace {

// An agent that closes its output and runs until the gate opens. It ignores SIGTERM, and the client has no limit
// for its grace, thus only the gate ends it, with code 7.
struct ClosedOutput {
    std::string gate_path = workspace() + "/gate";
    AcpClient client{options(gate_path)};
    caliper_test::Gate gate{gate_path};

    static AcpClientOptions options(const std::string& gate) {
        AcpClientOptions o = stub_options({"--close-output", "--ignore-stop", "--gate", gate});
        o.kill_grace_ms = std::numeric_limits<int>::max();
        return o;
    }

    // The events up to `kind`, or up to the exit of the agent.
    std::vector<AcpEvent> until(AcpEventKind kind) {
        std::vector<AcpEvent> out;
        AcpEvent ev;
        while (client.wait(&ev, -1)) {
            out.push_back(ev);
            if (ev.kind == kind || ev.kind == AcpEventKind::agent_exited) break;
        }
        return out;
    }
};

}  // namespace

TEST_CASE("an agent that closes its output and runs on is reported as exited only after its end") {
    ClosedOutput agent;
    AcpClient& c = agent.client;
    open_session(c);
    REQUIRE(c.prompt("hello").ok());
    const std::vector<AcpEvent> before = agent.until(AcpEventKind::protocol_fault);
    REQUIRE(before.back().kind == AcpEventKind::protocol_fault);
    CHECK(before.back().error.code == "rpc.closed");
    CHECK(before.back().error.message == "The other side closed its output.");
    // The agent runs, thus its turn is open and no exit is in the queue.
    CHECK(c.turn_active());
    AcpEvent ev;
    CHECK_FALSE(c.poll(&ev));

    REQUIRE(agent.gate.open());
    const std::vector<AcpEvent> after = agent.until(AcpEventKind::agent_exited);
    REQUIRE(after.size() == 2);
    CHECK(after[0].kind == AcpEventKind::turn_ended);
    CHECK(after[0].error.message == "The agent stopped during the turn.");
    REQUIRE(after[1].kind == AcpEventKind::agent_exited);
    CHECK(after[1].has_exit_status);
    CHECK(after[1].exit_status.code == 7);
    CHECK(after[1].error.message == "The agent exited with exit code 7.");
    CHECK(caliper_test::no_child());
    c.shutdown();
    CHECK_FALSE(c.poll(&ev));   // one exit, also after the shutdown
}

TEST_CASE("a shutdown while the client stops an agent waits for its exit") {
    ClosedOutput agent;
    open_session(agent.client);
    REQUIRE(agent.client.prompt("hello").ok());
    // The reader thread stops the process from this event on, and the shutdown starts at the same time.
    REQUIRE(agent.until(AcpEventKind::protocol_fault).back().kind == AcpEventKind::protocol_fault);
    REQUIRE(agent.gate.open());
    agent.client.shutdown();
    CHECK(caliper_test::no_child());
    std::vector<AcpEvent> events;
    AcpEvent ev;
    while (agent.client.poll(&ev)) events.push_back(ev);
    REQUIRE(events.size() == 2);
    CHECK(events[0].kind == AcpEventKind::turn_ended);
    CHECK(events[1].kind == AcpEventKind::agent_exited);
    CHECK(events[1].exit_status.code == 7);
}

TEST_CASE("an agent that closes its output and then ends by itself keeps its exit code") {
    ClosedOutput agent;
    open_session(agent.client);
    REQUIRE(agent.gate.open());
    REQUIRE(agent.client.prompt("hello").ok());
    const std::vector<AcpEvent> events = agent.until(AcpEventKind::agent_exited);
    REQUIRE(events.back().has_exit_status);
    CHECK(events.back().exit_status.code == 7);
}

TEST_CASE("an agent that closes its input and runs on is stopped, and the reason names the input") {
    AcpClient c(stub_options({"--close-input"}));
    open_session(c);
    REQUIRE(c.prompt("hello").ok());
    // The client sees the closed input at its next write.
    AcpEvent ev;
    REQUIRE(c.wait(&ev, -1));
    CHECK(ev.text == "Closed.");
    REQUIRE(c.cancel().ok());
    std::vector<AcpEvent> events;
    while (!find(events, AcpEventKind::agent_exited) && c.wait(&ev, -1)) events.push_back(ev);
    REQUIRE(events.size() == 3);
    CHECK(events[0].error.message == "The other side stopped reading its input.");
    CHECK(events[1].kind == AcpEventKind::turn_ended);
    CHECK(events[2].has_exit_status);
    CHECK(events[2].error.message == "The agent exited with signal 15.");
    CHECK(caliper_test::no_child());
}

TEST_CASE("an agent that speaks another protocol version is refused") {
    AcpClient c(stub_options({"--version-reply", "2"}));
    Error e = c.start();
    CHECK(e.code == "acp.version_unsupported");
    CHECK(e.message.find("version 2") != std::string::npos);
    CHECK_FALSE(c.agent_running());
}

TEST_CASE("an agent that needs a login says so and gets no key") {
    AcpClient c(stub_options({"--auth-required"}));
    REQUIRE(c.start().ok());
    Error e = c.new_session(workspace(), {});
    CHECK(e.code == "acp.auth_required");
    CHECK(e.message.find("Stub login") != std::string::npos);
    CHECK(c.authenticate("not-advertised", 1000).code == "acp.bad_argument");
}

TEST_CASE("a turn that fails or ends badly is reported, and the session goes on") {
    AcpClient c(stub_options());
    open_session(c);
    REQUIRE(c.prompt("error").ok());
    auto events = run_turn(c);
    const AcpEvent* end = find(events, AcpEventKind::turn_ended);
    REQUIRE(end);
    CHECK(end->error.code == "acp.prompt_failed");
    CHECK(end->error.message.find("on purpose") != std::string::npos);

    REQUIRE(c.prompt("nostop").ok());
    events = run_turn(c);
    end = find(events, AcpEventKind::turn_ended);
    REQUIRE(end);
    CHECK(end->error.code == "acp.bad_response");

    REQUIRE(c.prompt("still alive").ok());
    CHECK(message_text(run_turn(c)) == "You said: still alive");
}

TEST_CASE("a missing agent or one that is not an ACP agent fails to start") {
    AcpClientOptions o;
    o.agent_argv = {"caliper-no-such-agent"};
    AcpClient missing(o);
    CHECK(missing.start().code == "process.not_found");

    AcpClientOptions none;
    AcpClient empty(none);
    CHECK(empty.start().code == "acp.bad_argument");

    // A program that writes noise and exits: initialize fails, and its stderr
    // is kept as a bounded log.
    AcpClientOptions noisy;
    noisy.agent_argv = {kChild, "spew", "100000"};
    noisy.stderr_log_bytes = 1000;
    noisy.request_timeout_ms = 5000;
    AcpClient bad(noisy);
    Error e = bad.start();
    CHECK(e.code == "acp.agent_exited");
    CHECK(bad.stderr_log().size() <= 1000);
    CHECK(bad.stderr_log().size() > 0);
}

TEST_CASE("the event queue is bounded and says when it dropped events") {
    AcpClientOptions o = stub_options();
    o.max_events = 4;
    AcpClient c(o);
    open_session(c);
    REQUIRE(c.prompt("hello").ok());
    // The stub answers this request after it sends the turn result. This leaves all events queued.
    REQUIRE(c.authenticate("stub-login", 0).ok());
    CHECK_FALSE(c.turn_active());
    AcpEvent ev;
    REQUIRE(c.poll(&ev));
    CHECK(ev.kind == AcpEventKind::protocol_fault);
    CHECK(ev.error.code == "acp.events_dropped");
    std::vector<AcpEvent> rest;
    while (c.poll(&ev)) rest.push_back(ev);
    CHECK(rest.size() <= o.max_events);
    REQUIRE(find(rest, AcpEventKind::turn_ended));
    CHECK(find(rest, AcpEventKind::current_mode));
}

namespace {

struct ScopedEnvVar {
    std::string key;
    bool had_old = false;
    std::string old_val;

    ScopedEnvVar(const char* name, const char* value) : key(name) {
        if (const char* cur = std::getenv(name)) {
            had_old = true;
            old_val = cur;
        }
        if (value) ::setenv(key.c_str(), value, 1);
        else ::unsetenv(key.c_str());
    }
    ~ScopedEnvVar() {
        if (had_old) ::setenv(key.c_str(), old_val.c_str(), 1);
        else ::unsetenv(key.c_str());
    }
};

}  // namespace

TEST_CASE("default ACP silence options use 30 s default and honor CALIPER_ACP_SILENCE_MS") {
    ScopedEnvVar clear_global("CALIPER_WATCHDOG_SILENCE_MS", nullptr);
    ScopedEnvVar clear_acp("CALIPER_ACP_SILENCE_MS", nullptr);

    CHECK(default_acp_silence_ms() == 30000);
    AcpClientOptions def;
    CHECK(def.request_timeout_ms == 30000);
    CHECK(def.stall_timeout_ms == 30000);

    {
        ScopedEnvVar global("CALIPER_WATCHDOG_SILENCE_MS", "12s");
        CHECK(default_acp_silence_ms() == 12000);
        AcpClientOptions from_global;
        CHECK(from_global.request_timeout_ms == 12000);
        CHECK(from_global.stall_timeout_ms == 12000);

        ScopedEnvVar specific("CALIPER_ACP_SILENCE_MS", "4500ms");
        CHECK(default_acp_silence_ms() == 4500);
        AcpClientOptions from_acp;
        CHECK(from_acp.request_timeout_ms == 4500);
        CHECK(from_acp.stall_timeout_ms == 4500);
    }
}

// The two peers share one clock. Give a silence call and an unanswered
// cancellation the same interval. A second cancellation expires halfway
// through it. Progress then renews only the silence call.
static void check_progress(bool external) {
    ChannelPair pair = make_pipe_channel_pair();
    REQUIRE(pair.error.ok());
    JsonRpcPeer a(std::move(pair.a));
    JsonRpcPeer b(std::move(pair.b));
    std::promise<json> request;
    b.on_request("work", [&](const json& id, const json&) { request.set_value(id); });
    b.on_request("silent", [](const json&, const json&) {});
    a.start();
    b.start();

    auto cancellation = [&](int interval) {
        auto reply = std::make_shared<std::promise<RpcResult>>();
        const auto id = a.call_async("silent", json::object(), 0, [reply](RpcResult result) {
            reply->set_value(std::move(result));
        });
        REQUIRE(a.set_call_timeout(id, interval));
        return reply->get_future();
    };
    // Each half spans two reader polls, one for the deadline and one for
    // the expiry pass when the first poll starts before the request.
    const int half = 2 * JsonRpcOptions{}.poll_ms;
    auto work = std::async(std::launch::async, [&] { return a.call_sync("work", json::object(), 2 * half); });
    const auto id = request.get_future().get();
    auto cancelled = cancellation(2 * half);
    CHECK(cancellation(half).get().error.code == "rpc.timeout");
    if (external) a.note_progress();
    else CHECK(b.notify("progress", json::object()).ok());
    CHECK(cancelled.get().error.code == "rpc.timeout");
    CHECK(b.respond(id, json{{"done", true}}).ok());
    const auto result = work.get();
    REQUIRE_MESSAGE(result.ok(), result.error.code << ": " << result.error.message);
    CHECK(result.result["done"] == true);
    CHECK(a.call_sync("silent", json::object(), JsonRpcOptions{}.poll_ms).error.code == "rpc.timeout");
    b.close();
    a.close();
}

TEST_CASE("JsonRpcPeer call_sync survives past timeout_ms on progress notifications and fails when silent") {
    check_progress(false);
}

TEST_CASE("JsonRpcPeer note_progress extends silence calls, set_call_timeout is hard, and oversized spam expires") {
    check_progress(true);

    // The pipe supplies backpressure. The reader discards bytes after the
    // line limit, and none of those bytes can renew the outstanding call.
    ChannelPair pair = make_pipe_channel_pair();
    REQUIRE(pair.error.ok());
    JsonRpcOptions opt;
    const std::string method = "oversized_spam";
    const json request = {{"jsonrpc", "2.0"}, {"method", method}, {"params", json::object()}, {"id", 1}};
    opt.max_message_bytes = request.dump().size() + 1;  // one request with its newline
    JsonRpcPeer a(std::move(pair.a), opt);
    a.start();
    std::atomic<bool> stop{false};
    std::thread spammer([&] {
        const std::string chunk(opt.max_message_bytes + 1, 'x');
        while (!stop.load()) {
            std::size_t written = 0;
            const auto status = pair.b->write(chunk.data(), chunk.size(), &written, -1);
            if (status == IoStatus::eof || status == IoStatus::error) break;
        }
    });
    const auto result = a.call_sync(method, json::object(), opt.poll_ms);
    stop.store(true);
    spammer.join();
    a.close();
    CHECK(result.error.code == "rpc.timeout");
}

TEST_CASE("an active streaming turn never emits stalled past stall_timeout_ms while a silent turn does") {
    // One active turn must cross the same silence interval as the stalled turn below.
    {
        AcpClientOptions o = stub_options();
        o.stall_timeout_ms = 500;
        AcpClient c(o);
        open_session(c);
        REQUIRE(c.prompt("slow").ok());

        std::vector<AcpEvent> events;
        const auto t0 = std::chrono::steady_clock::now();
        bool cancelled = false;
        AcpEvent ev;
        while (c.wait(&ev, -1)) {
            events.push_back(ev);
            if (!cancelled &&
                count(events, AcpEventKind::agent_message_chunk) > 0 &&
                std::chrono::steady_clock::now() - t0 >= std::chrono::milliseconds(o.stall_timeout_ms)) {
                REQUIRE(c.cancel().ok());
                cancelled = true;
            }
            if (ev.kind == AcpEventKind::turn_ended || ev.kind == AcpEventKind::agent_exited) break;
        }
        CHECK(cancelled);
        CHECK(count(events, AcpEventKind::agent_message_chunk) > 0);
        CHECK(count(events, AcpEventKind::stalled) == 0);
        const AcpEvent* end = find(events, AcpEventKind::turn_ended);
        REQUIRE(end);
        CHECK(end->stop_reason == "cancelled");
    }

    // Silent turn with stall_timeout_ms = 500 emits stalled cleanly formatted in ms.
    {
        AcpClientOptions o = stub_options();
        o.stall_timeout_ms = 500;
        AcpClient c(o);
        open_session(c);
        REQUIRE(c.prompt("stall").ok());
        auto events = run_turn(c, nullptr, true);
        CHECK(count(events, AcpEventKind::stalled) == 1);
        const AcpEvent* stalled = find(events, AcpEventKind::stalled);
        REQUIRE(stalled);
        CHECK(stalled->error.code == "acp.stalled");
        CHECK(stalled->error.message.find("500 ms") != std::string::npos);
        CHECK(message_text(events) == "Back.");
        const AcpEvent* end = find(events, AcpEventKind::turn_ended);
        REQUIRE(end);
        CHECK(end->stop_reason == "end_turn");
    }
}
