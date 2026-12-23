// Approval, permission files and API ownership while the sidecar uses
// the command port and the hidden app draws. The agent is a local script.
#include "protocol/env_gen.h"

#include <core/commands/journal.h>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using nlohmann::json;

#ifndef _WIN32
#include "../../../../tests/support/scripted_app.h"

namespace {

fs::path fresh(const std::string& name) {
    const fs::path dir = fs::path(CALIPER_BLUEPRINT_TEST_TMP) / name;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    return fs::canonical(dir);
}

std::string read_file(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

size_t count(const std::string& text, const std::string& what) {
    size_t n = 0;
    for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) ++n;
    return n;
}

// The journal's commands from the origin agent, by name.
std::map<std::string, int> agent_commands(const fs::path& ws) {
    std::map<std::string, int> out;
    const auto journal = caliper_builder::read_journal((ws / "journal" / "commands.jsonl").string());
    for (const auto& e : journal.events)
        if (e.origin == caliper_builder::CommandOrigin::agent) ++out[e.name];
    return out;
}

// The agent refers to the metrics source and the curves and rows panels
// by these IDs. The two records give the series an interval.
struct ChatApp {
    fs::path root, ws, data, decisions, gates;
    Proc child;

    explicit ChatApp(const std::string& name)
        : root(fresh(name)), ws(root / "ws"), data(root / "data"),
          decisions(root / "decisions.txt"), gates(root / "gates") {
        for (const auto& dir : {ws / "data", data, gates, root / "apps"}) fs::create_directories(dir);
        std::ofstream(decisions).close();
    }

    void dashboard() const {
        std::ofstream(ws / "data/run42_metrics.csv") << "step,loss,accuracy,lr\n0,2.1,0.1,0.000015\n1,2,0.12,0.00003\n";
        std::ofstream build(root / "build.jsonl");
        for (const auto& row : json::array({
                 {{"name", "data.import"}, {"args", {{"paths", {"data/run42_metrics.csv"}}, {"run", true}}}},
                 {{"name", "blueprint.new"}, {"args", {{"title", "Run 42"}}}},
                 {{"name", "source.add"}, {"args", {{"id", "metrics"}, {"catalog", "table:run42_metrics"}}}},
                 {{"name", "panel.create"},
                  {"args", {{"id", "curves"}, {"primitive", "series"},
                            {"bind", {{"x", "metrics.step"}, {"y", {"metrics.loss", "metrics.accuracy"}}}}}}},
                 {{"name", "panel.create"},
                  {"args", {{"id", "rows"}, {"primitive", "table"}, {"bind", {{"rows", "metrics"}}},
                            {"place", {{"target", "curves"}, {"where", "below"}}}}}},
                 {{"name", "instrument.save"}, {"args", {{"id", "run42-dashboard"}, {"overwrite", true}}}},
                 {{"name", "instrument.open"}, {"args", {{"id", "run42-dashboard"}}}}}))
            build << row.dump() << "\n";
    }

    bool run(const std::string& steps, const std::vector<std::string>& extra = {}) {
        const char* exe = std::getenv(caliper_env::kTestCaliperExe);
        if (!exe || !*exe) {
            std::printf("caliper_side_chat_app skipped: needs %s\n", caliper_env::kTestCaliperExe);
            return false;
        }
        std::vector<std::string> args = {"--hidden", "--workspace", ws.string()};
        args.insert(args.end(), extra.begin(), extra.end());
        std::vector<std::string> env = {
            std::string(caliper_env::kDataDir) + "=" + data.string(),
            std::string(caliper_env::kUserInstrumentsDir) + "=" + (root / "apps").string(),
            std::string(caliper_env::kTestApprovals) + "=" + decisions.string(),
            std::string(caliper_env::kAgentOffline) + "=1", std::string(caliper_env::kApi) + "=",
            "ANTHROPIC_API_KEY=", "OPENAI_API_KEY="};
        std::string script = "patience event; ";
        if (extra.empty()) {
            dashboard();
            env.push_back(std::string(caliper_env::kCommandScript) + "=" + (root / "build.jsonl").string());
            script += "tab run42-dashboard; ";
        }
        env.push_back(std::string(caliper_env::kTestBlueprintUi) + "=" + script + steps);
        REQUIRE(child.start(exe, args, env));
        const int code = caliper_test::script_exit(child);
        if (child.text.find("[renderer] metal") == std::string::npos) {
            std::printf("caliper_side_chat_app skipped: no Metal device\n");
            return false;
        }
        REQUIRE(code == 0);
        REQUIRE(child.text.find("[ui] done") != std::string::npos);
        return true;
    }

    void stub() const {
        const json settings = {{"agent", "custom"}, {"custom_name", "Stub agent"},
                               {"custom_command", "'" + std::string(CALIPER_CHAT_STUB_AGENT) + "'"}, {"open", true}};
        std::ofstream(data / "side-chat.json") << settings.dump();
    }
};

}  // namespace

TEST_CASE("chat app: the agent needs approval for a panel and loses private API access on exit" *
          doctest::test_suite("app")) {
    ChatApp app("chat-app");
    const auto& gates = app.gates;
    const auto& data = app.data;
    // The person's settings, with keys the app does not know: none of them
    // may move the API off loopback or onto another port.
    {
        json s = {{"agent", "custom"},
                  {"custom_name", "Stub agent"},
                  {"custom_command", "'" + std::string(CALIPER_CHAT_STUB_AGENT) + "' --gate-dir '" + gates.string() + "'"},
                  {"open", false},
                  {"api_address", "0.0.0.0"},
                  {"api_port", 80}};
        std::ofstream(data / "side-chat.json") << s.dump();
    }
    const std::string ui =
        "press page:chat; press chat:input; type Add a panel of the learning rate; key enter; "
        "chat item tool catalog.describe in_progress; touch " + (gates / "turn").string() +
        "; chat item approval panel.create waiting; cards 1; append " + app.decisions.string() +
        " approve panel.create agent; chat item stop - DONE; chat get " + (app.root / "chat-read.json").string() +
        "; press chat:input; type copy-api; key enter; wait-file " + (gates / "env-seen.txt").string() +
        "; chat until ready; press chat:input; type Compare the first and the last layer; key enter; chat until exited; quit";
    if (!app.run(ui)) return;
    const auto& log = app.child.text;
    // The agent's panel.create reached the command layer from the origin
    // agent, after the person's approval on the cards.
    CHECK(agent_commands(app.ws)["panel.create"] == 1);
    CHECK(log.find("panel.create (agent) approved") != std::string::npos);
    // A second window's read of the turn: chat.get from the origin ui gave
    // every item and the header as the pane held them (the step compares
    // them), with the agent's call and its approval row decided.
    CHECK(log.find("[ui] chat get: ") != std::string::npos);
    {
        const json read = json::parse(read_file(app.root / "chat-read.json"), nullptr, false);
        REQUIRE(read.is_object());
        CHECK(read["header"]["agent"] == "Stub agent");
        bool person = false, approved = false;
        for (const json& it : read["items"]) {
            person = person || (it["kind"] == "person" && it.value("text", "") == "Add a panel of the learning rate");
            approved = approved || (it["kind"] == "approval" && it.value("command", "") == "panel.create" &&
                                    it.value("status", "") == "approved");
        }
        CHECK(person);
        CHECK(approved);
    }
    // The chat started Caliper API on loopback, whatever the settings say,
    // and stopped it when its agent ended.
    const std::string started = "[chat] Caliper API started on 127.0.0.1:";
    REQUIRE(log.find(started) != std::string::npos);
    const auto start = log.find(started) + started.size();
    CHECK(log.substr(start, log.find('\n', start) - start) != "80");
    CHECK(log.find("[api] Caliper API on http://127.0.0.1:") != std::string::npos);   // the line --api prints
    CHECK(log.find("0.0.0.0") == std::string::npos);
    CHECK(log.find("[chat] Caliper API stopped on 127.0.0.1:") != std::string::npos);
    CHECK_FALSE(fs::exists(data / "api.json"));
    // The agent reached Caliper with a token of its own, origin agent, in an
    // API file of its own, which went when its session ended; the person's
    // token, printed on the start line, is in none of what the agent was given
    // (its API file, the app's api.json, its environment), and api.json holds
    // a token for outside agents, not the person's and not the agent's.
    {
        const std::string mark = "with the session token ";
        const size_t at = log.find(mark);
        REQUIRE(at != std::string::npos);
        size_t e = at + mark.size();
        while (e < log.size() && (std::isalnum((unsigned char)log[e]) || log[e] == '_' || log[e] == '-')) ++e;
        const std::string person = log.substr(at + mark.size(), e - at - mark.size());
        // caliper_net::random_token() makes each token: 32 characters of
        // base64url from 24 random bytes (src/protocol/net/hub.h).
        const size_t token_chars = 32;
        REQUIRE(person.size() == token_chars);
        const json agent_file = json::parse(read_file(gates / "api-seen.json"), nullptr, false);
        const json api_file = json::parse(read_file(gates / "api-json-seen.json"), nullptr, false);
        REQUIRE(agent_file.is_object());
        REQUIRE(api_file.is_object());
        const std::string agent_token = agent_file["token"];
        CHECK(agent_token.size() == token_chars);
        CHECK(agent_token != person);
        CHECK(agent_token != api_file["token"].get<std::string>());
        CHECK(api_file["token"].get<std::string>() != person);
        CHECK(read_file(gates / "env-seen.txt").find(person) == std::string::npos);
        CHECK(read_file(gates / "env-seen.txt").find(agent_token) == std::string::npos);
        const std::string agent_path = read_file(gates / "api-seen-path.txt");
        CHECK(agent_path.find("api-agent-") != std::string::npos);
        CHECK_FALSE(fs::exists(agent_path));
        // The token went into no argument of caliper-mcp: only the file's path did.
        CHECK(log.find(agent_token) == std::string::npos);
    }
    // The settings were saved with the pane open, and only the keys the app writes.
    const std::string saved = read_file(data / "side-chat.json");
    CHECK(saved.find("\"open\": true") != std::string::npos);
    CHECK(saved.find("api_address") == std::string::npos);
    CHECK(saved.find(CALIPER_CHAT_STUB_AGENT) != std::string::npos);
}

TEST_CASE("chat app: plot attention entropy per layer while it trains, from the in-app chat (the agent is a script)" *
          doctest::test_suite("app")) {
    const char* exe = std::getenv(caliper_env::kTestCaliperExe);
    const char* producer_exe = std::getenv(caliper_env::kTestProducerExe);
    const char* instruments = std::getenv(caliper_env::kTestInstruments);
    if (!exe || !*exe || !producer_exe || !*producer_exe || !instruments || !*instruments) {
        std::printf("caliper_side_chat_app skipped: needs %s, %s and %s\n", caliper_env::kTestCaliperExe,
                    caliper_env::kTestProducerExe, caliper_env::kTestInstruments);
        return;
    }
    ChatApp app("chat-live");
    app.stub();
    // Use the six layers of the live attention producer. It publishes one
    // entropy series per layer. The agent adds
    // three more sources and builds three panels from the resulting set.
    constexpr int layers = 6;
    constexpr int sources = layers + 3;
    constexpr int panels = 3;
    {
        std::ofstream d(app.decisions);
        for (int i = 0; i < sources; ++i) d << "approve source.add agent\n";
        for (int i = 0; i < panels; ++i) d << "approve panel.create agent\n";
        d << "approve layout.set agent\napprove blueprint.new agent\napprove instrument.save agent\n";
    }
    Proc producer;
    REQUIRE(producer.start(producer_exe, {"--layers", std::to_string(layers)}, {}));
    const std::string marker = "[producer] hub ";
    REQUIRE(producer.read_until(marker));
    const auto at = producer.text.find(marker) + marker.size();
    while (producer.text.find('\n', at) == std::string::npos && !producer.eof) producer.read_some(-1);
    const auto end = producer.text.find('\n', at);
    REQUIRE(end != std::string::npos);
    const std::string link = producer.text.substr(at, end - at);
    const std::string ui =
        "page live; catalog live:attn; catalog live:attn.entropy; press chat:input; "
        "type Plot attention entropy per layer while it trains; key enter; chat item tool catalog.list completed; "
        "chat item stop - DONE; press chat:input; type Compare the first and the last layer; key enter; chat until exited; quit";
    if (!app.run(ui, {"--instruments", instruments, "--url", link, "--api", "--api-port", "0"})) return;
    const auto& log = app.child.text;
    // The script built the blueprint over the live sources through the command
    // layer, every edit approved on the cards, and opened it.
    std::map<std::string, int> cmds = agent_commands(app.ws);
    CHECK(cmds["blueprint.new"] == 1);
    CHECK(cmds["source.add"] == sources);   // the entropy, the attention, the layers' entropy and one per layer
    CHECK(cmds["panel.create"] == panels);
    CHECK(cmds["layout.set"] == 1);
    // The person approved each blueprint edit on its card.
    CHECK(count(log, "(agent) approved") == cmds["source.add"] + cmds["panel.create"] + cmds["layout.set"]);
    // The person started the API with --api: the chat neither started nor stopped it.
    CHECK(log.find("[chat] Caliper API started") == std::string::npos);
    CHECK(log.find("[chat] Caliper API stopped") == std::string::npos);
}

TEST_CASE("chat app: permission modes, a revoked rule and undo apply to the agent's commands" *
          doctest::test_suite("app")) {
    ChatApp app("chat-modes");
    app.stub();
    const auto& ws = app.ws;
    const auto& data = app.data;
    // A saved Allow all for both principals: the app loads it at launch.
    const fs::path perms = data / "agent-permissions.json";
    std::ofstream(perms) << R"({"version": 1, "modes": {"chat": "allow_all", "mcp": "allow_all"}, "rules": []})";
    fs::permissions(perms, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace);
    const auto d = app.decisions.string();
    const std::string ui =
        "chat mode allow_all; settings open; press settings:chat:ask; press settings:close; "
        "chat mode ask; press chat:input; "
        R"(type call panel_patch {"id":"curves","patch":{"title":"Asked"}}; key enter; )"
        "chat item approval panel.patch waiting; cards 1; append " + d + " session panel.patch agent; "
        "chat until ready; press chat:input; "
        R"(type call panel_patch {"id":"curves","patch":{"title":"Session rule"}}; key enter; )"
        "chat item applied panel.patch; chat until ready; press chat:input; "
        R"(type call panel_create {"id":"note","primitive":"text","options":{"text":"Saved"}}; key enter; )"
        "chat item approval panel.create waiting; cards 1; append " + d + " always panel.create agent; chat until ready; "
        "settings open; settings rules 1; press settings:revoke:custom:panel.create; settings rules 0; press settings:close; "
        "press chat:input; key shift+tab; chat mode accept_edits; press chat:input; "
        R"(type call panel_create {"id":"note2","primitive":"text","options":{"text":"Accepted"}}; key enter; )"
        "chat item applied panel.create; chat until ready; press chat:undo; chat item applied panel.create undone; "
        "press chat:input; key shift+tab; chat mode read_only; press chat:input; "
        R"(type call panel_patch {"id":"curves","patch":{"title":"Refused"}}; key enter; )"
        "chat item tool panel.patch failed; chat until ready; "
        "press chat:permission; press chat:mode:allow_all; chat mode allow_all; press chat:input; "
        R"(type call panel_remove {"id":"note"}; key enter; )"
        "chat item applied panel.remove; chat until ready; press chat:input; "
        R"(type call instrument_save {"overwrite":true}; key enter; )"
        "chat item approval instrument.save waiting; cards 1; append " + d + " approve instrument.save agent; "
        "chat until ready; press chat:end-allow-all; chat mode ask; settings open; press settings:chat:read_only; "
        "press settings:close; chat mode read_only; quit";
    if (!app.run(ui)) return;
    const auto& log = app.child.text;
    // The journal: each command with what let it run.
    std::vector<std::string> seen;
    const auto journal = caliper_builder::read_journal((ws / "journal" / "commands.jsonl").string());
    for (const auto& e : journal.events) {
        if (e.origin == caliper_builder::CommandOrigin::ui && e.name != "history.undo") continue;
        seen.push_back(std::string(caliper_builder::command_origin_name(e.origin)) + " " + e.name + " " + e.event + " " +
                       (e.ok ? "ok" : e.error) + (e.allowed_by.empty() ? "" : " " + e.allowed_by));
    }
    const std::vector<std::string> want = {
        "agent panel.patch do ok",                        // the card's answer: for this session
        "agent panel.patch do ok session_rule",           // the rule of this session
        "agent panel.create do ok",                       // Always allow: approved, then revoked
        "agent panel.create do ok accept_edits",          // Accept edits
        "ui history.undo undo ok",                        // the APPLIED row's Undo
        "agent panel.patch do command.denied",            // Read only
        "agent panel.remove do ok allow_all",             // Allow all
        "agent instrument.save do ok",                    // an overwrite still asks, under Allow all
    };
    CHECK(seen == want);
    // The saved file: owner-only, the chat's saved mode, mcp's Allow all kept, the rule revoked.
    const std::string saved = read_file(perms);
    CHECK(saved.find("\"chat\": \"read_only\"") != std::string::npos);
    CHECK(saved.find("\"mcp\": \"allow_all\"") != std::string::npos);
    CHECK(saved.find("panel.create") == std::string::npos);
    CHECK((fs::status(perms).permissions() & fs::perms::all) == (fs::perms::owner_read | fs::perms::owner_write));
    CHECK(log.find("[approval] ap-1 panel.patch (agent) rule for this session") != std::string::npos);
    CHECK(log.find("[approval] ap-2 panel.create (agent) rule saved") != std::string::npos);
}

TEST_CASE("chat app: a rule that the person writes into agent-permissions.json while the app runs applies with no "
          "restart, and a file with an error grants nothing" *
          doctest::test_suite("app")) {
    ChatApp app("chat-rules-file");
    app.stub();
    const auto& ws = app.ws;
    const auto& data = app.data;
    // The person's own file, with one rule for the chat's agent, not yet
    // finished: it is not JSON, so it grants nothing.
    const fs::path perms = data / "agent-permissions.json";
    const std::string unfinished = R"({"version": 1, "rules": [{"agent": "custom", "command": "panel.patch"})";
    std::ofstream(perms, std::ios::binary) << unfinished;
    fs::permissions(perms, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace);
    const std::string ui =
        "settings rules 0; press chat:input; "
        R"(type call panel_patch {"id":"curves","patch":{"title":"Denied"}}; key enter; )"
        "chat item approval panel.patch waiting; cards 1; append " + app.decisions.string() +
        " deny panel.patch agent; chat until ready; append " + perms.string() + " ]}; settings rules 1; press chat:input; "
        R"(type call panel_patch {"id":"curves","patch":{"title":"By the file"}}; key enter; )"
        "chat item applied panel.patch; chat until ready; quit";
    if (!app.run(ui)) return;
    const auto& log = app.child.text;
    // One reload, of the finished file, and the app never wrote over the person's text.
    CHECK(count(log, "[session] agent-permissions.json reloaded") == 1);
    CHECK(read_file(perms) == unfinished + "]}\n");
    // The journal: the denied card, then the run that the file's rule allowed.
    std::vector<std::string> seen;
    const auto journal = caliper_builder::read_journal((ws / "journal" / "commands.jsonl").string());
    for (const auto& e : journal.events) {
        if (e.origin != caliper_builder::CommandOrigin::agent) continue;
        seen.push_back(e.name + " " + (e.ok ? "ok" : e.error) + (e.allowed_by.empty() ? "" : " " + e.allowed_by));
    }
    CHECK(seen == std::vector<std::string>{"panel.patch command.denied", "panel.patch ok saved_rule"});
}

#endif
