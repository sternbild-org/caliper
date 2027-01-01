// Caliper API's command endpoints over a real builder session
// (src/app/api/session_gateway.h): the app's API server (api_server.h) in
// this process, a caliper_builder::Session over a temporary workspace behind
// it, and a fake frame thread that does what the app's frame loop does: it
// takes the API's calls, answers those of API v0, and drains the session's
// command queue. Everything is driven over HTTP on 127.0.0.1, and the last
// case runs the built caliper-mcp as a child against the server's API file.
// Nothing here opens a window. POSIX only, like the other socket tests.
#include "runtime/interface_engine/luau_checks.h"
#include <doctest/doctest.h>

#include "app/api/api_server.h"
#include "app/api/session_gateway.h"
#include "caliper/live_net.h"
#include "protocol/base/sha256.h"
#include "protocol/net/sha1.h"
#include "protocol/net/wire.h"
#include "protocol/net/ws.h"
#include "protocol/net/ws_client.h"
#include "../support/test_temp.h"

#include "core/commands/tests/agent_exposure.h"
#include "../support/mcp_child.h"

#include <core/commands/command_table.h>
#include <core/session/runner_commands.h>
#include <core/session/frame_snapshot.h>
#include <core/session/session.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include "../support/library_host.h"
#include "../support/mcp_connection.h"
#include "../support/test_wait.h"

namespace fs = std::filesystem;
namespace wire = caliper_net::wire;
namespace exposure_test = caliper_builder::exposure_test;
using nlohmann::json;

namespace {

const std::string kToken = "api_commands_token-0123456789abcdef";      // the person's: origin api
const std::string kMcpToken = "api_commands_mcp-token-0123456789abcd";  // the API file's: origin mcp
std::string g_mcp_token;     // an MCP connection of the running SessionApp: origin mcp
std::string g_agent_token;   // issued by the running SessionApp: origin agent
std::string g_session_token;   // a browser session's (api_server.h, THE BROWSER SESSION): origin ui

// The token whose origin a request runs from: the origin is the token's, and
// X-Caliper-Origin, which these helpers still send, is ignored.
const std::string& token_for(const std::string& origin) {
    if (origin == "mcp") return g_mcp_token;
    if (origin == "agent") return g_agent_token;
    if (origin == "ui") return g_session_token;
    return kToken;
}

// ---- raw HTTP -----------------------------------------------------------------------------
struct Response {
    int status = 0;
    std::map<std::string, std::string> headers;   // names lower-cased
    std::string body;
    json value() const {
        json j = json::parse(body, nullptr, false);
        REQUIRE_MESSAGE(!j.is_discarded(), "not JSON: " << body);
        return j;
    }
};

Response parse_response(const std::string& raw) {
    Response r;
    const size_t end = raw.find("\r\n\r\n");
    if (raw.size() < 12 || end == std::string::npos) return r;
    r.status = std::atoi(raw.substr(9, 3).c_str());
    std::istringstream head(raw.substr(0, end));
    std::string line;
    std::getline(head, line);
    while (std::getline(head, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t c = line.find(':');
        if (c == std::string::npos) continue;
        std::string name = line.substr(0, c);
        for (char& ch : name) ch = (char)std::tolower((unsigned char)ch);
        size_t v = c + 1;
        while (v < line.size() && line[v] == ' ') ++v;
        r.headers[name] = line.substr(v);
    }
    r.body = raw.substr(end + 4);
    return r;
}

int open_socket(uint16_t port) {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    if (::connect(fd, (sockaddr*)&a, sizeof a) != 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

Response read_response(int fd) {
    std::string out;
    char buf[65536];
    for (;;) {
        const ssize_t r = ::recv(fd, buf, sizeof buf, 0);
        if (r <= 0) break;
        out.append(buf, (size_t)r);
    }
    ::close(fd);
    return parse_response(out);
}

int send_request(uint16_t port, const std::string& method, const std::string& target, const std::string& extra,
                 const std::string& body = {}) {
    const int fd = open_socket(port);
    REQUIRE(fd >= 0);
    const std::string r = method + " " + target + " HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) + "\r\n" +
                          extra + "\r\n" + body;
    ::send(fd, r.data(), r.size(), 0);
    return fd;
}

std::string bearer(const std::string& origin = {}) { return "Authorization: Bearer " + token_for(origin) + "\r\n"; }

Response get(uint16_t port, const std::string& target) {
    return read_response(send_request(port, "GET", target, bearer()));
}

// POST /v0/commands/<name> on a socket of its own; read the answer with read_response().
int send_command(uint16_t port, const std::string& name, const json& args, const std::string& origin = {},
                 const std::string& group = {}, const std::string& preview = {}) {
    const std::string body = args.dump();
    std::string extra = bearer(origin) + "Content-Type: application/json\r\nContent-Length: " +
                        std::to_string(body.size()) + "\r\n";
    if (!origin.empty()) extra += "X-Caliper-Origin: " + origin + "\r\n";
    if (!group.empty()) extra += "X-Caliper-Group: " + group + "\r\n";
    if (!preview.empty()) extra += "X-Caliper-Preview: " + preview + "\r\n";
    return send_request(port, "POST", "/v0/commands/" + name, extra, body);
}

// The envelope of one command, which must come with 200.
json command(uint16_t port, const std::string& name, const json& args, const std::string& origin = {},
             const std::string& group = {}, const std::string& preview = {}) {
    const Response r = read_response(send_command(port, name, args, origin, group, preview));
    INFO(name << ": " << r.status << " " << r.body.substr(0, 1000));
    REQUIRE(r.status == 200);
    json env = r.value();
    auto& response = name == "approval.result" && env.value("ok", false)
        ? env.at("result").at("response") : env;
    caliper_test::follow_command_job(response, [&](const json& query) {
        return command(port, "events.wait", query, origin).at("result");
    });
    CHECK(env["id"].get<std::string>().rfind("api-", 0) == 0);
    return env;
}

std::string error_code(const json& env) {
    INFO(env.dump());
    REQUIRE(env["ok"] == false);
    return env["error"]["code"].get<std::string>();
}

std::string approval_id(int fd) {
    const Response response = read_response(fd);
    REQUIRE(response.status == 200);
    const json env = response.value();
    REQUIRE(error_code(env) == "command.needs_approval");
    return env.at("error").at("approval").get<std::string>();
}

// HELLO as a viewer on the stream; true once WELCOME arrives.
bool viewer_handshake(uint16_t port, std::string* why) {
    caliper_net::Client c;
    if (!c.connect("ws://127.0.0.1:" + std::to_string(port) + "/v3/stream?token=" + kToken, why)) return false;
    bool open = false;
    for (;;) {
        for (auto& e : c.poll(-1)) {
            using T = caliper_net::Event::Type;
            if (e.type == T::Closed) {
                *why = "closed: " + e.reason;
                return false;
            }
            if (e.type == T::Open && !open) {
                open = true;
                wire::Hello h;
                h.role = CALIPER_NET_ROLE_VIEWER;
                std::vector<uint8_t> b;
                REQUIRE(wire::encode(h, &b));
                c.send(b.data(), b.size());
            }
            if (e.type == T::Message) {
                wire::Message m;
                if (!wire::decode(e.data.data(), e.data.size(), &m).ok()) continue;
                if (std::holds_alternative<wire::Welcome>(m)) {
                    c.close();
                    return true;
                }
            }
        }
    }
}

// ---- the app: the API server, a session and a frame thread ----------------------------------
struct SessionApp {
    fs::path root;
    std::unique_ptr<caliper_builder::Session> session;
    std::unique_ptr<caliper_api::Server> server;
    std::unique_ptr<caliper_test::McpConnection> mcp;
    std::thread frame;
    std::atomic<bool> stop{false};

    // `permissions`, when given, is the text of a saved agent-permissions.json
    // that the session reads as it opens, as the app does at launch.
    explicit SessionApp(caliper_api::Options o = caliper_api::Options(), const std::string& permissions = {})
        : root(caliper_test::unique_temp_path("caliper-api-commands")) {
        fs::create_directories(root);
        // Review of blueprint edits is off here, so that an agent's edit answers at
        // once; the review case below turns it on for one origin.
        caliper_builder::SessionOptions session_options;
        session_options.review.agent = false;
        session_options.review.mcp = false;
        if (!permissions.empty()) {
            fs::create_directories(root / "app-data");
            session_options.permissions_file = (root / "app-data" / "agent-permissions.json").string();
            std::ofstream(session_options.permissions_file) << permissions;
            fs::permissions(session_options.permissions_file, fs::perms::owner_read | fs::perms::owner_write,
                            fs::perm_options::replace);
        }
        caliper_builder::Session::Open opened =
            caliper_builder::Session::open(caliper_ui::luau_checks(), (root / "workspace").string(), session_options);
        REQUIRE_MESSAGE(opened.error.ok(), opened.error.message);
        session = std::move(opened.session);
        o.port = 0;
        // Keep a browser link valid until the page opens, even if the host suspends the test.
        if (!o.now_ms) o.now_ms = [] { return uint64_t{0}; };
        o.token = kToken;
        o.mcp_token = kMcpToken;
        o.info_json = "{\"host\":\"test\"}";
        server = std::make_unique<caliper_api::Server>(std::move(o));
        server->set_command_gateway(caliper_api::make_session_gateway(*session));
        std::string err;
        REQUIRE_MESSAGE(server->start(&err), err);
        g_agent_token = server->issue_token("agent");
        mcp = std::make_unique<caliper_test::McpConnection>(server->port(), kMcpToken);
        g_mcp_token = mcp->token();
        // The frame thread, as the app's frame loop: it names itself to the
        // registry, takes the API's calls and drains the command queue.
        frame = std::thread([this] {
            session->queue().bind_to_current_thread();
            while (!stop.load()) {
                for (const caliper_api::Call& c : server->take()) {
                    if (c.kind == caliper_api::Call::Kind::Instruments) server->reply(c.ticket, 200, "{\"instruments\":[]}");
                    else server->reply(c.ticket, 404, caliper_api::error_json("not in this test"));
                }
                session->queue().drain();
            }
            session->queue().shutdown(caliper_builder::End(caliper_builder::EndReason::shutdown, "The test closed the queue.")); // Only the frame can apply the last job reply.
        });
    }
    // The end of the app: the last frame closes the queue and the session goes, while the server still runs.
    void end_session() {
        stop.store(true);
        if (frame.joinable()) frame.join();
        if (session) session->close();
        session.reset();
    }
    ~SessionApp() {
        end_session();
        mcp.reset();
        server->stop();
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    uint16_t port() const { return server->port(); }
    friend uint16_t port_of(const SessionApp& a) { return a.server->port(); }

    // The command response already identifies an approval. Read the registry on its owner thread.
    std::string pending_approval(const std::string& name, const std::string& origin) {
        return caliper_test::on_drain(*session, [&] {
            for (const auto& p : session->registry().pending_approvals())
                if (p.invocation.name == name && caliper_builder::command_origin_name(p.invocation.origin) == origin)
                    return p.approval;
            return std::string{};
        });
    }
};

// A blueprint with one instrument id, saved once, so that saving again overwrites.
void save_one_instrument(uint16_t port) {
    REQUIRE(command(port, "blueprint.new", {{"title", "Dash"}}, "mcp")["ok"] == true);
    const json saved = command(port, "instrument.save", json::object(), "mcp");
    INFO(saved.dump());
    REQUIRE(saved["ok"] == true);
}

// The arguments of panel.create for a text panel.
json note(const std::string& text) {
    return {{"id", "note"}, {"primitive", "text"}, {"options", {{"text", text}}}};
}

}  // namespace

TEST_CASE("api commands: the table, a read, blueprint edits and undo over a real session") {
    SessionApp app;
    const uint16_t port = app.port();

    const Response table = get(port, "/v0/commands");
    REQUIRE(table.status == 200);
    CHECK(table.value() == caliper_builder::command_table_to_json());
    const auto all = exposure_test::listed_names(table.value()["commands"]);
    CHECK(all.count("history.undo") == 1);
    CHECK(all.count("history.redo") == 1);
    const auto expected = exposure_test::agent_commands();
    for (const std::string origin : {"mcp", "agent"}) {
        CAPTURE(origin);
        const Response t = read_response(send_request(port, "GET", "/v0/commands", bearer(origin)));
        REQUIRE(t.status == 200);
        CHECK(exposure_test::listed_names(t.value()["commands"]) == expected);
    }

    // A read.
    const json listed = command(port, "instrument.list", json::object());
    REQUIRE(listed["ok"] == true);
    CHECK(listed["result"]["instruments"] == json::array());
    const json none = command(port, "blueprint.get", json::object());
    CHECK(none["ok"] == true);
    CHECK(none["result"] == json({{"open", false}}));

    // Blueprint edits, which run on the frame thread, with a group from the header.
    CHECK(command(port, "blueprint.new", {{"title", "Dash"}}, "mcp", "turn-1")["ok"] == true);
    const json made = command(port, "panel.create",
                              {{"id", "note"}, {"primitive", "text"}, {"options", {{"text", "Hi"}}}}, "agent");
    INFO(made.dump());
    REQUIRE(made["ok"] == true);
    CHECK(made["result"]["applied"] == true);
    const json got = command(port, "blueprint.get", json::object());
    REQUIRE(got["ok"] == true);
    CHECK(got["result"]["id"].is_null());
    CHECK(got["result"]["json"]["instrument"]["title"] == "Dash");
    REQUIRE(app.session->open_blueprint().has_value());
    CHECK(app.session->open_blueprint()->blueprint.panels.size() == 1);
    const json history = command(port, "history.list", json::object());
    REQUIRE(history["ok"] == true);
    REQUIRE(history["result"]["undo"].size() == 2);
    CHECK(history["result"]["undo"][0]["origin"] == "agent");
    CHECK(history["result"]["undo"][1]["group"] == "turn-1");
    CHECK(history["result"]["undo"][1]["origin"] == "mcp");

    // Undo and redo are the person's: an agent's call is refused. A program
    // undoes through history.undo, which removes the panel; redo brings it back.
    CHECK(command(port, "history.undo", json::object(), "mcp")["error"]["code"] == "command.not_allowed");
    const json undone = command(port, "history.undo", json::object());
    INFO(undone.dump());
    REQUIRE(undone["ok"] == true);
    CHECK(app.session->open_blueprint()->blueprint.panels.empty());
    CHECK(app.session->open_blueprint()->blueprint.instrument.title == std::optional<std::string>("Dash"));
    CHECK(command(port, "history.redo", json::object())["ok"] == true);
    CHECK(app.session->open_blueprint()->blueprint.panels.size() == 1);

    // An edit that names a stacked preview in X-Caliper-Preview applies to the
    // preview, not to the open blueprint; only the person commits it.
    const json begun = command(port, "preview.begin", {{"id", "try"}}, "agent");
    INFO(begun.dump());
    REQUIRE(begun["ok"] == true);
    const json patched = command(port, "panel.patch", {{"id", "note"}, {"patch", {{"title", "Draft"}}}}, "agent", {},
                                 "try");
    INFO(patched.dump());
    REQUIRE(patched["ok"] == true);
    CHECK_FALSE(app.session->open_blueprint()->blueprint.panels[0].title.has_value());
    const json diff = command(port, "preview.diff", {{"id", "try"}}, "agent");
    REQUIRE(diff["ok"] == true);
    CHECK(diff["result"]["edits"] == 1);
    CHECK(diff["result"]["diff"].get<std::string>().find("Draft") != std::string::npos);
    CHECK(error_code(command(port, "preview.commit", {{"id", "try"}}, "agent")) == "preview.not_allowed");
    CHECK(error_code(command(port, "panel.patch", {{"id", "note"}, {"patch", {{"title", "x"}}}}, "agent", {},
                             "Not A Preview")) == "command.invalid_invocation");
    CHECK(command(port, "preview.discard", {{"id", "try"}}, "agent")["ok"] == true);

    // What the command layer refuses comes with 200.
    CHECK(error_code(command(port, "no.such", json::object())) == "command.unknown");
    const json bad = command(port, "blueprint.new", {{"title", 5}});
    CHECK(error_code(bad) == "command.invalid_args");
    CHECK(bad["error"]["where"].get<std::string>().rfind("args", 0) == 0);
    CHECK(error_code(command(port, "blueprint.new", {{"title", "X"}}, "mcp", "not a group")) == "command.invalid_invocation");
    CHECK(error_code(command(port, "panel.create", {{"id", "note"}, {"primitive", "text"}}, "mcp")) != "");
    // An invalid group or name ran nothing.
    CHECK(app.session->open_blueprint()->blueprint.instrument.title == std::optional<std::string>("Dash"));
}

TEST_CASE("a viewer control reaches its producer through the session journal") {
    caliper_api::Options options;
    options.allow_control = true;
    SessionApp app(options);
    const auto url = "ws://127.0.0.1:" + std::to_string(app.port()) + "/v3/stream?token=" + kToken;
    using Client = caliper_net::Client;
    using Type = caliper_net::Event::Type;
    auto send = [](Client& peer, const wire::Message& message) {
        std::vector<std::uint8_t> bytes;
        REQUIRE(wire::encode(message, &bytes));
        REQUIRE(peer.send(bytes.data(), bytes.size()));
    };
    auto connect = [&](Client& peer, wire::Hello hello) {
        std::string error;
        REQUIRE_MESSAGE(peer.connect(url, &error), error);
        hello.capabilities = {CALIPER_NET_CAP_CONTROLS};
        for (;;) {
            for (const auto& e : peer.poll(-1)) {
                REQUIRE_MESSAGE(e.type != Type::Closed, e.reason);
                if (e.type == Type::Open) send(peer, hello);
                if (e.type != Type::Message) continue;
                wire::Message m;
                REQUIRE(wire::decode(e.data.data(), e.data.size(), &m).ok());
                REQUIRE(std::holds_alternative<wire::Welcome>(m));
                return;
            }
        }
    };
    wire::Identity id;
    id.id = "clp-control";
    id.script = "train.py";
    id.pid = 1;
    id.start_unix_ms = 1; // One producer identity for the lifetime of the test.
    Client producer, viewer;
    wire::Hello script;
    script.role = CALIPER_NET_ROLE_PRODUCER;
    script.session = id.to_json();
    connect(producer, script);
    wire::Hello person;
    person.role = CALIPER_NET_ROLE_VIEWER;
    connect(viewer, person);
    send(viewer, wire::Attach{id.id});
    wire::Control pause;
    pause.request_id = 1; // The first request on this connection.
    pause.op = CALIPER_NET_OP_PAUSE;
    send(viewer, pause);
    // Poll once without a wait to flush before the producer starts its read.
    viewer.poll(0);
    while (viewer.queued_bytes()) viewer.poll(-1);
    for (;;) {
        for (const auto& e : producer.poll(-1)) {
            REQUIRE_MESSAGE(e.type != Type::Closed, e.reason);
            if (e.type != Type::Message) continue;
            wire::Message message;
            REQUIRE(wire::decode(e.data.data(), e.data.size(), &message).ok());
            if (const auto* control = std::get_if<wire::Control>(&message)) {
                CHECK(control->op == pause.op);
                const auto journal = caliper_builder::read_journal(app.session->workspace() + "/journal/commands.jsonl");
                REQUIRE(journal.events.size() == 1);
                CHECK(journal.events.front().origin == caliper_builder::CommandOrigin::viewer);
                CHECK(journal.events.front().name == "run.pause");
                CHECK(journal.events.front().args == json{{"op", "pause"}});
                return;
            }
        }
    }
}

TEST_CASE("api commands: the viewer token opens the blueprint page and runs its reads from the viewer origin only") {
    caliper_api::Options o;
    o.viewer_token = "api_viewer_token-0123456789abcdef";
    o.blueprint_page_html = "<!doctype html><title>Blueprint</title>";
    SessionApp app(o);
    const uint16_t port = app.port();
    const std::string viewer = "Authorization: Bearer " + o.viewer_token + "\r\n";
    auto as_viewer = [&](const std::string& name, const json& args, const std::string& extra = {}) {
        const std::string body = args.dump();
        return read_response(send_request(port, "POST", "/v0/commands/" + name,
                                          viewer + extra + "Content-Type: application/json\r\nContent-Length: " +
                                              std::to_string(body.size()) + "\r\n",
                                          body));
    };
    REQUIRE(command(port, "blueprint.new", {{"title", "Dash"}})["ok"] == true);
    REQUIRE(command(port, "panel.create", note("Hi"))["ok"] == true);
    REQUIRE(command(port, "instrument.save", json::object())["ok"] == true);
    CHECK(app.server->blueprint_url() == "http://127.0.0.1:" + std::to_string(port) + "/v0/blueprint?token=" + o.viewer_token);

    // The page, with the viewer token in its address, and with the session token.
    const Response page = read_response(send_request(port, "GET", "/v0/blueprint?token=" + o.viewer_token + "&instrument=dash", ""));
    CHECK(page.status == 200);
    CHECK(page.body == o.blueprint_page_html);
    CHECK(page.headers.at("content-type") == "text/html; charset=utf-8");
    CHECK(page.headers.at("content-security-policy").find("connect-src 'self'") != std::string::npos);
    CHECK(page.headers.at("referrer-policy") == "no-referrer");
    CHECK(get(port, "/v0/blueprint").status == 200);
    CHECK(read_response(send_request(port, "GET", "/v0/blueprint", "")).status == 401);

    // The page's three reads, from the viewer origin.
    const Response got = as_viewer("blueprint.get", {{"instrument", "dash"}});
    REQUIRE(got.status == 200);
    CHECK(got.value()["result"]["json"]["panel"][0]["id"] == "note");
    const auto job = as_viewer("instrument.list", json::object()).value().at("result").at("job");
    json query{{"job", job}, {"snapshot", true}};
    for (;;) {
        const auto events = as_viewer("events.wait", query).value().at("result");
        REQUIRE_FALSE(events.at("events").empty());
        const auto& last = events.at("events").back();
        REQUIRE(last.at("command") == "instrument.list");
        REQUIRE_FALSE(last.contains("code"));
        if (last.at("state") == "done") {
            CHECK(last.at("result").at("instruments").size() == 1);
            break;
        }
        query = {{"job", job}, {"cursor", events.at("cursor")}, {"session", events.at("session")}, {"follow", true}};
    }
    CHECK_FALSE(as_viewer("events.wait", {{"snapshot", true}}).value().at("ok").get<bool>());
    const auto other = read_response(send_command(port, "instrument.list", json::object(), "api", "", "")).value();
    CHECK(as_viewer("events.wait", {{"snapshot", true}, {"job", other.at("result").at("job")}})
              .value().at("result").at("events").empty());
    const Response data = as_viewer("panel.data", {{"instrument", "dash"}, {"panel", "note"}});
    REQUIRE(data.status == 200);
    CHECK(data.value()["result"]["data"]["value"].is_null());
    CHECK(as_viewer("panel.data", {{"instrument", "dash"}, {"panel", "note"}}, "X-Caliper-Origin: viewer\r\n").status == 200);
    CHECK(as_viewer("panel.data", {{"instrument", "dash"}, {"panel", "note"}}, "X-Caliper-Origin: api\r\n").status == 400);

    // The command reaches the session. The server fixture has no window for the PNG route.
    CHECK(as_viewer("capture.frame", json::object()).status == 200);
    CHECK(read_response(send_request(port, "GET", "/v0/capture.png", viewer)).status == 404);
    // Other commands, endpoints and the stream remain private.
    for (const char* name : {"panel.remove", "blueprint.set_text", "instrument.save", "data.query", "history.undo"}) {
        CAPTURE(name);
        CHECK(as_viewer(name, json::object()).status == 403);
    }
    for (const char* path : {"/v0/info", "/v0/instruments", "/v0/commands", "/v0/approvals/ap-1"}) {
        CAPTURE(path);
        CHECK(read_response(send_request(port, "GET", path, viewer)).status == 403);
    }
    CHECK(read_response(send_request(port, "POST", "/v0/instruments/x/launch", viewer)).status == 403);
    caliper_net::Client c;
    std::string why;
    bool refused = !c.connect("ws://127.0.0.1:" + std::to_string(port) + "/v3/stream?token=" + o.viewer_token, &why);
    while (!refused) {
        for (const auto& event : c.poll(-1)) {
            REQUIRE(event.type != caliper_net::Event::Type::Open);
            if (event.type == caliper_net::Event::Type::Closed) refused = true;
        }
    }
    CHECK(refused);

    // The session token runs from its own origin, whatever X-Caliper-Origin
    // claims: a claim of viewer neither lowers nor raises it.
    CHECK(command(port, "panel.data", {{"instrument", "dash"}, {"panel", "note"}}, "viewer")["ok"] == true);
    REQUIRE(app.session->open_blueprint().has_value());
    CHECK(app.session->open_blueprint()->blueprint.panels.size() == 1);
}

namespace {

// A model runner that records the starts that reach it (runner_commands.h).
struct StartRecorder final : caliper_builder::ModelRunner {
    std::mutex mu;
    std::vector<caliper_builder::RunEntry> runs;
    std::vector<caliper_builder::RunStartRequest> starts;
    std::vector<caliper_builder::RunForkRequest> forks;
    caliper_builder::RunInterpreter interp;
    caliper_builder::RunInterpreter interpreter(bool) override {
        std::lock_guard<std::mutex> g(mu);
        return interp;
    }
    std::vector<caliper_builder::RunEntry> list() override {
        std::lock_guard<std::mutex> g(mu);
        return runs;
    }
    caliper_builder::Error start(const caliper_builder::RunStartRequest& r, caliper_builder::RunEntry* out) override {
        std::lock_guard<std::mutex> g(mu);
        starts.push_back(r);
        out->id = "train-" + std::to_string(starts.size());
        out->script = r.script;
        return {};
    }
    caliper_builder::Error fork(const caliper_builder::RunForkRequest& r, caliper_builder::RunEntry* out) override {
        std::lock_guard<std::mutex> g(mu);
        forks.push_back(r);
        out->id = r.id.empty() ? "train-2" : r.id;
        out->script = "scripts/train.py";
        out->parent = r.parent;
        out->params = r.params;
        return {};
    }
    caliper_builder::Error stop(const std::string&, double, caliper_builder::RunEntry*) override {
        return caliper_builder::Error(caliper_builder::kRunNotFound, "There is no run to stop.");
    }
    caliper_builder::Error logs(const std::string&, int, std::vector<std::string>*) override {
        return caliper_builder::Error(caliper_builder::kRunNotFound, "There is no run.");
    }
    caliper_builder::RunControl* control_of(const std::string&, caliper_builder::Error* error) override {
        *error = caliper_builder::Error(caliper_builder::kRunNotFound, "There is no run.");
        return nullptr;
    }
    caliper_builder::Error show_run(const std::string&) override {
        return caliper_builder::Error(caliper_builder::kRunNotFound, "There is no run.");
    }
    size_t started() {
        std::lock_guard<std::mutex> g(mu);
        return starts.size();
    }
    size_t forked() {
        std::lock_guard<std::mutex> g(mu);
        return forks.size();
    }
};

// The start (POST with a launch code) or the end (DELETE with its token) of a browser session.
Response session_request(uint16_t port, const std::string& method, const std::string& token) {
    return read_response(
        send_request(port, method, "/v0/session", "Authorization: Bearer " + token + "\r\nContent-Length: 0\r\n"));
}

// The page's exchange of a new launch code, as Open in Browser's link gives
// it; the browser session token, which token_for("ui") then gives.
std::string open_browser_session(SessionApp& app) {
    const std::string code = app.server->issue_launch_code();
    const Response r = session_request(app.port(), "POST", code);
    REQUIRE(r.status == 200);
    g_session_token = r.value()["token"].get<std::string>();
    return g_session_token;
}

// The decision enters the queue before the reply to approval.decide.
// The next command reads the result in the same order.
json decided_outcome(uint16_t port, const std::string& approval, const std::string& origin = "ui") {
    return command(port, "approval.result", {{"approval", approval}}, origin).at("result").at("response");
}

}  // namespace

TEST_CASE("api commands: the browser session runs the person's instrument page, Runs panel and tabs from origin ui") {
    SessionApp app;
    const uint16_t port = app.port();
    REQUIRE(command(port, "blueprint.new", {{"title", "Dash"}})["ok"] == true);
    REQUIRE(command(port, "panel.create", note("Hi"))["ok"] == true);
    REQUIRE(command(port, "instrument.save", json::object())["ok"] == true);
    open_browser_session(app);
    // One command of each family reaches the command layer as the person's own:
    // none is refused for its origin.
    for (const auto& [name, args] : std::vector<std::pair<std::string, json>>{
             {"instrument.list", json::object()},
             {"instrument.open", {{"id", "dash"}}},
             {"blueprint.get", json::object()},
             {"panel.data", {{"panel", "note"}}},
             {"cursor.get", json::object()},
             {"state.get", json::object()},
             {"selection.get", json::object()},
             {"run.state", json::object()},
             {"app.detach", json::object()},
             {"app.open_tab", {{"id", "dash"}}},
             {"app.decide_save", {{"question", "1"}, {"decision", "cancel"}}},
             {"run.list", json::object()},
             {"run.stop", {{"run", "mnist"}}},
             {"approval.decide", {{"approval", "ap-404"}, {"decision", "deny"}}}}) {
        CAPTURE(name);
        const json env = command(port, name, args, "ui");
        INFO(env.dump().substr(0, 600));
        if (env["ok"] == false) {
            CHECK(env["error"]["code"] != "command.not_allowed");
            CHECK(env["error"]["code"] != "command.invalid_invocation");
        }
    }
    CHECK(command(port, "instrument.list", json::object(), "ui")["ok"] == true);
    // Outside the list: refused before the command layer.
    for (const char* name : {"blueprint.set_text", "instrument.save", "loader.run", "data.import", "history.undo",
                             "intervene.set", "provenance.approve"}) {
        CAPTURE(name);
        CHECK(read_response(send_command(port, name, json::object(), "ui")).status == 403);
    }
    CHECK(app.session->open_blueprint()->blueprint.panels.size() == 1);
}

namespace {

// A run that a browser control acts on: its attachment and the values it receives.
struct AttachedRun final : caliper_builder::RunControl {
    std::mutex lock;
    std::vector<std::pair<std::string, json>> sent;
    caliper_builder::RunState state() override {
        caliper_builder::RunState s;
        s.attached = true;
        s.control = true;
        s.state = "running";
        caliper_builder::RunParam lr;
        lr.name = "lr";
        lr.type = "number";
        lr.value = 0.01;
        s.params.push_back(lr);
        return s;
    }
    caliper_builder::Error set_param(const std::string& name, const json& value) override {
        std::lock_guard<std::mutex> g(lock);
        sent.push_back({name, value});
        return {};
    }
    std::string control_session() const override { return "train.py/17/42/1/2"; }
    caliper_builder::Error run_action(const std::string&) override { return {}; }
    caliper_builder::Error pause(caliper_builder::RunPauseOp, std::int64_t) override { return {}; }
};

json control_command(uint16_t port, const std::string& name, const json& args, const std::string& context) {
    const std::string body = args.dump();
    const std::string extra = bearer("ui") + "Content-Type: application/json\r\nContent-Length: " +
                              std::to_string(body.size()) + "\r\n" + context;
    const Response r = read_response(send_request(port, "POST", "/v0/commands/" + name, extra, body));
    INFO(r.status << " " << r.body);
    REQUIRE(r.status == 200);
    return r.value();
}

}  // namespace

// A control in the browser window gives its command the context that the app
// window gives (api_server.h, THE COMMAND LAYER): the command layer refuses a
// value for a run that the control did not show, keeps a drag value out of the
// journal and records the release with the control's id.
TEST_CASE("api commands: a browser control acts on the run that it showed, as a control of the app window") {
    AttachedRun run;
    SessionApp app;
    const uint16_t port = app.port();
    caliper_test::on_drain(*app.session, [&] { app.session->set_run_control(&run); });
    open_browser_session(app);
    const std::string panel = "X-Caliper-Source-Panel: lr%20slider\r\n";
    const json lr{{"name", "lr"}, {"value", 0.02}};

    const json stale = control_command(port, "run.set_param", lr, panel + "X-Caliper-Control-Attachment: train.py%2F17%2F41%2F1%2F2\r\n");
    CHECK(error_code(stale) == "run.not_attached");
    const std::string shown = "X-Caliper-Control-Attachment: train.py%2F17%2F42%2F1%2F2\r\n";
    CHECK(control_command(port, "run.set_param", lr, panel + shown + "X-Caliper-Parameter-Drag: 1\r\n")["ok"] == true);
    CHECK(control_command(port, "run.set_param", lr, panel + shown)["ok"] == true);
    {
        std::lock_guard<std::mutex> g(run.lock);
        CHECK(run.sent.size() == 2);
    }
    // The refusal and the release have a journal entry, and the drag value has none.
    const auto journal = caliper_builder::read_journal(app.session->workspace() + "/journal/commands.jsonl");
    std::vector<caliper_builder::JournalEvent> set;
    for (const auto& e : journal.events)
        if (e.name == "run.set_param") set.push_back(e);
    REQUIRE(set.size() == 2);
    CHECK_FALSE(set[0].ok);
    CHECK(set[0].error == "run.not_attached");
    CHECK(set[1].ok);
    CHECK(set[1].origin == caliper_builder::CommandOrigin::ui);
    CHECK(set[1].client == "browser");
    caliper_test::on_drain(*app.session, [&] { app.session->set_run_control(nullptr); });
}

// page.snapshot (core/session/page_snapshot.h): the browser session and the viewer token read
// the snapshot of the open instrument, written on the encoder's thread, and a name that is not saved is
// refused as panel.data refuses it.
TEST_CASE("api commands: page.snapshot answers the browser session and the viewer token") {
    caliper_api::Options o;
    o.viewer_token = "api_viewer_token-0123456789abcdef";
    SessionApp app(o);
    const uint16_t port = app.port();
    REQUIRE(command(port, "blueprint.new", {{"title", "Dash"}})["ok"] == true);
    REQUIRE(command(port, "panel.create", note("Hi"))["ok"] == true);
    REQUIRE(command(port, "instrument.save", json::object())["ok"] == true);
    open_browser_session(app);
    const json first = command(port, "page.snapshot", {{"instrument", "dash"}}, "ui");
    REQUIRE(first["ok"] == true);
    const json& r = first["result"];
    CHECK(r["displayed"] == true);
    CHECK(r["instrument"] == "dash");
    CHECK(r["blueprint"]["text"].get<std::string>().find("\"note\"") != std::string::npos);
    REQUIRE(r["frame"]["panels"].size() == 1);
    CHECK(r["frame"]["panels"][0]["panel"] == "note");
    // With both versions known, only the versions come back.
    const json same = command(port, "page.snapshot",
                              {{"instrument", "dash"}, {"known_blueprint", r["blueprint_version"]}, {"known_frame", r["frame_version"]}},
                              "ui");
    CHECK(same["result"]["frame_version"] == r["frame_version"]);
    CHECK_FALSE(same["result"].contains("frame"));
    CHECK_FALSE(same["result"].contains("blueprint"));
    // An instrument that is not saved is refused as panel.data refuses it.
    const json other = command(port, "page.snapshot", {{"instrument", "other"}}, "ui");
    CHECK(other["ok"] == false);
    CHECK(error_code(other) == error_code(command(port, "panel.data", {{"instrument", "other"}, {"panel", "note"}}, "ui")));
    // The viewer token reads the same snapshot.
    const std::string body = json{{"instrument", "dash"}}.dump();
    const Response viewer = read_response(send_request(port, "POST", "/v0/commands/page.snapshot",
                                                       "Authorization: Bearer " + o.viewer_token +
                                                           "\r\nContent-Type: application/json\r\nContent-Length: " +
                                                           std::to_string(body.size()) + "\r\n",
                                                       body));
    REQUIRE(viewer.status == 200);
    CHECK(viewer.value()["result"]["frame_version"] == r["frame_version"]);
    // A held read must leave the encoder and the drain free for a second reader and an edit.
    const auto held = send_command(port, "page.snapshot", {{"follow", true}, {"known_frame", r["frame_version"]}},
                                   "ui", "", "");
    CHECK(command(port, "page.snapshot", json::object(), "ui")["result"]["frame_version"] == r["frame_version"]);
    REQUIRE(command(port, "panel.patch", {{"id", "note"}, {"patch", {{"title", "New"}}}})["ok"] == true);
    caliper_test::on_drain(*app.session, [&] { app.session->publish_frame(); });
    const auto changed = read_response(held);
    REQUIRE(changed.status == 200);
    REQUIRE(changed.value()["ok"] == true);
    CHECK(changed.value()["result"]["frame_version"] != r["frame_version"]);
    CHECK(changed.value()["result"]["blueprint"]["text"].get<std::string>().find("New") != std::string::npos);
    // An agent is not shown the page's own read.
    CHECK(error_code(command(port, "page.snapshot", json::object(), "mcp")) == "command.not_allowed");
}

TEST_CASE("api commands: a page of the browser session shows its own instrument until it closes") {
    SessionApp app;
    const uint16_t port = app.port();
    for (const char* title : {"Dash", "Notes"}) {
        REQUIRE(command(port, "blueprint.new", {{"title", title}})["ok"] == true);
        REQUIRE(command(port, "panel.create", note(title))["ok"] == true);
        REQUIRE(command(port, "instrument.save", json::object())["ok"] == true);
    }
    const std::string token = open_browser_session(app);
    // The frame loop of the app: the windows of the present browser session stay, and the frame is published.
    const auto frame = [&] {
        std::shared_ptr<const caliper_builder::FrameSnapshot> out;
        caliper_test::on_drain(*app.session, [&] {
            app.session->keep_browser_windows(app.server->browser_connection());
            out = app.session->publish_frame();
        });
        return out;
    };
    const auto choose = [&] {
        const json answer = command(port, "page.snapshot", {{"window", "w1"}, {"instrument", "dash"}}, "ui");
        REQUIRE(answer["ok"] == true);
        CHECK(answer["result"]["displayed"] == true);
        const auto shown = frame();
        CHECK(shown->blueprint->instrument == "notes");
        REQUIRE(shown->pages.count("dash"));
        return answer["result"]["frame_version"];
    };

    const int held = send_command(port, "page.snapshot", {{"window", "w1"}, {"instrument", "dash"}, {"follow", true},
                                                          {"known_frame", choose()}}, "ui", "", "");
    // The answer of a later command shows that the session has the waiting request.
    REQUIRE(command(port, "cursor.get", json::object(), "ui")["ok"] == true);
    CHECK(frame()->pages.count("dash"));
    ::close(held);
    while (frame()->pages.count("dash")) std::this_thread::yield();

    choose();
    const Response ended = session_request(port, "DELETE", token);
    REQUIRE(ended.status < 300);
    CHECK(frame()->pages.empty());
}

TEST_CASE("api commands: approval.decide from the browser session approves and denies a parked run start") {
    SessionApp app;
    StartRecorder runner;
    const fs::path python = app.root / "python fixture";
    std::ofstream(python) << "# Interpreter fixture\n";
    runner.interp = {python.u8string(), "workspace"};
    fs::create_directories(app.root / "workspace" / "scripts");
    std::ofstream(app.root / "workspace" / "scripts" / "train.py") << "print('train')\n";
    caliper_test::on_drain(*app.session, [&] { app.session->set_model_runner(&runner); });
    const uint16_t port = app.port();
    open_browser_session(app);
    const json start{{"script", "scripts/train.py"}};

    // The start waits for its card, from the browser as from the app's panel.
    const json parked = command(port, "run.start", start, "ui");
    REQUIRE(error_code(parked) == "command.needs_approval");
    const std::string first = parked["error"]["approval"].get<std::string>();
    CHECK(app.pending_approval("run.start", "ui") == first);
    CHECK(runner.started() == 0);
    // The browser session receives the reviewed interpreter before it makes a decision.
    {
        const Response look = read_response(send_request(port, "GET", "/v0/approvals/" + first, bearer("ui")));
        REQUIRE(look.status == 200);
        const json body = look.value();
        CHECK(body["state"] == "pending");
        CHECK(body["name"] == "run.start");
        CHECK(body["origin"] == "ui");
        REQUIRE(body["review"].is_object());
        CHECK(body["review"] ==
              json{{"interpreter", {{"path", python.u8string()}, {"source", "workspace"}}}});
        CHECK(get(port, "/v0/approvals/" + first).value()["review"].is_null());
    }
    const json approve = command(port, "approval.decide", {{"approval", first}, {"decision", "approve"}}, "ui");
    REQUIRE(approve["ok"] == true);
    CHECK(approve["result"]["decision"] == "approve");
    CHECK(decided_outcome(port, first)["ok"] == true);
    CHECK(runner.started() == 1);

    {
        std::lock_guard<std::mutex> g(runner.mu);
        runner.interp = {"/usr/bin/python3", "path"};
    }
    const json again = command(port, "run.start", start, "ui");
    REQUIRE(error_code(again) == "command.needs_approval");
    const std::string second = again["error"]["approval"].get<std::string>();
    {
        const Response look = read_response(send_request(port, "GET", "/v0/approvals/" + second, bearer("ui")));
        REQUIRE(look.status == 200);
        const json body = look.value();
        REQUIRE(body["review"].is_object());
        CHECK(body["review"]["interpreter"] == json{{"path", "/usr/bin/python3"}, {"source", "path"}});
    }
    REQUIRE(command(port, "approval.decide", {{"approval", second}, {"decision", "deny"}}, "ui")["ok"] == true);
    CHECK(decided_outcome(port, second)["error"]["code"] == "command.denied");
    CHECK(runner.started() == 1);
    caliper_test::on_drain(*app.session, [&] { app.session->set_model_runner(nullptr); });
}

TEST_CASE("api commands: browser review preserves interpreter path bytes") {
    std::vector<caliper_builder::PendingApproval> pending(1);
    auto& card = pending.front();
    card.approval = "ap-1";
    card.invocation.name = "run.start";
    card.invocation.origin = caliper_builder::CommandOrigin::ui;
    card.invocation.client = "browser";
    card.invocation.connection = "owner";
    const auto review_for = [&](const std::string& connection) {
        const auto body = caliper_api::approval_state_json(card.approval, false, pending, connection);
        return json::parse(body).at("review");
    };

    const std::string valid = "/ws/caf\xc3\xa9 path/python";
    card.review = {{"interpreter", {{"path", valid}, {"source", "workspace"}}}};
    CHECK(review_for("owner") == card.review);

    const std::string bytes = "/ws/byte-\xff\\xff/python";
    card.review["interpreter"]["path"] = bytes;
    const std::string escaped = R"("/ws/byte-\xff\\xff/python")";
    CHECK(caliper_builder::run_card_field_text(bytes) == escaped);
    CHECK(review_for("owner") == json{{"interpreter", {{"path", escaped}, {"source", "workspace"}}}});
    CHECK(review_for("other").is_null());
    CHECK(card.review["interpreter"]["path"] == bytes);
}

TEST_CASE("api commands: approval.decide is refused to the api, mcp, agent and viewer tokens, and agents are not shown it") {
    caliper_api::Options o;
    o.viewer_token = "api_viewer_token-0123456789abcdef";
    SessionApp app(o);
    StartRecorder runner;
    runner.interp = {"/opt/python/bin/python", "option"};
    fs::create_directories(app.root / "workspace" / "scripts");
    std::ofstream(app.root / "workspace" / "scripts" / "train.py") << "print('train')\n";
    caliper_test::on_drain(*app.session, [&] { app.session->set_model_runner(&runner); });
    const uint16_t port = app.port();
    open_browser_session(app);
    const json parked = command(port, "run.start", {{"script", "scripts/train.py"}}, "ui");
    REQUIRE(error_code(parked) == "command.needs_approval");
    const json decide{{"approval", parked["error"]["approval"]}, {"decision", "approve"}};
    for (const char* origin : {"api", "mcp", "agent"}) {
        CAPTURE(origin);
        CHECK(error_code(command(port, "approval.decide", decide, origin)) == "command.not_allowed");
    }
    const std::string body = decide.dump();
    const Response viewer = read_response(send_request(
        port, "POST", "/v0/commands/approval.decide",
        "Authorization: Bearer " + o.viewer_token + "\r\nContent-Type: application/json\r\nContent-Length: " +
            std::to_string(body.size()) + "\r\n",
        body));
    CHECK(viewer.status == 403);
    // The card still waits for the person, and nothing started.
    CHECK(app.pending_approval("run.start", "ui") == parked["error"]["approval"].get<std::string>());
    CHECK(runner.started() == 0);
    // The browser cannot read the interpreter or decide across sessions or origins.
    const auto lookup = [&](const std::string& approval) {
        const Response r = read_response(send_request(port, "GET", "/v0/approvals/" + approval, bearer("ui")));
        REQUIRE(r.status == 200);
        return r.value();
    };
    const int held = send_command(port, "run.start", {{"script", "scripts/train.py"}}, "mcp");
    const std::string agents = approval_id(held);
    REQUIRE_FALSE(agents.empty());
    CHECK(error_code(command(port, "approval.cancel", {{"approval", agents}}, "ui")) == "command.not_allowed");
    const json agent_card = lookup(agents);
    CHECK(agent_card["state"] == "pending");
    CHECK(agent_card["review"].is_null());
    CHECK(error_code(command(port, "approval.decide", {{"approval", agents}, {"decision", "approve"}}, "ui")) ==
          "command.not_allowed");
    open_browser_session(app);   // a new link and a new session end the first
    const json old_card = lookup(decide["approval"].get<std::string>());
    CHECK(old_card["state"] == "pending");
    CHECK(old_card["review"].is_null());
    CHECK(error_code(command(port, "approval.decide", decide, "ui")) == "command.not_allowed");
    CHECK(app.session->queue().deny(agents).get().error.code == "command.denied");
    CHECK(error_code(command(port, "approval.result", {{"approval", agents}}, "ui")) == "command.not_allowed");
    CHECK(app.session->queue().deny(decide.at("approval").get<std::string>()).get().error.code == "command.denied");
    // The new browser session shares the origin and client of the first one, but owns no earlier card.
    CHECK(error_code(command(port, "approval.result", {{"approval", decide.at("approval")}}, "ui")) ==
          "command.not_allowed");
    CHECK(runner.started() == 0);
    // The table an agent's token is shown leaves it out; the person's has it.
    auto names = [&](const std::string& origin) {
        std::set<std::string> out;
        const json table = read_response(send_request(port, "GET", "/v0/commands", bearer(origin))).value();
        for (const auto& c : table["commands"]) out.insert(c["name"].get<std::string>());
        return out;
    };
    REQUIRE(names("api").size() == caliper_builder::command_table().size());
    CHECK(names("mcp").count("approval.decide") == 0);
    CHECK(names("agent").count("approval.decide") == 0);
    CHECK(names("api").count("approval.decide") == 1);
    app.session->registry().cancel_pending();
    caliper_test::on_drain(*app.session, [&] { app.session->set_model_runner(nullptr); });
}

TEST_CASE("api commands: the blueprint page's WebAssembly views come from one folder, by their three names, with either token") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::current_path() / "blueprint-assets-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const std::string loader = "export const CALIPER_VIEWS_KINDS = [];\n";
    const std::string wasm("\0asm\x01\0\0\0", 8);
    std::ofstream(dir / "caliper-views-loader.js", std::ios::binary) << loader;
    std::ofstream(dir / "caliper-views.wasm", std::ios::binary) << wasm;
    std::ofstream(dir / "api.json", std::ios::binary) << "{\"token\": \"secret\"}";
    caliper_api::Options o;
    o.viewer_token = "api_viewer_token-0123456789abcdef";
    o.blueprint_page_html = "<!doctype html><title>Blueprint</title>";
    o.blueprint_assets_dir = dir.string();
    SessionApp app(o);
    const uint16_t port = app.port();
    const std::string q = "?token=" + o.viewer_token;
    const Response js = read_response(send_request(port, "GET", "/v0/blueprint/caliper-views-loader.js" + q, ""));
    CHECK(js.status == 200);
    CHECK(js.body == loader);
    CHECK(js.headers.at("content-type") == "text/javascript; charset=utf-8");
    const Response w = read_response(send_request(port, "GET", "/v0/blueprint/caliper-views.wasm" + q, ""));
    CHECK(w.status == 200);
    CHECK(w.body == wasm);
    CHECK(w.headers.at("content-type") == "application/wasm");
    // A missing file, a file of the folder by another name, a path and no token.
    CHECK(read_response(send_request(port, "GET", "/v0/blueprint/caliper-views.js" + q, "")).status == 404);
    CHECK(read_response(send_request(port, "GET", "/v0/blueprint/api.json" + q, "")).status == 404);
    CHECK(read_response(send_request(port, "GET", "/v0/blueprint/../caliper-views.wasm" + q, "")).status != 200);
    CHECK(read_response(send_request(port, "GET", "/v0/blueprint/caliper-views.wasm", "")).status == 401);
    // The page may load them and compile WebAssembly, from its own origin only. A page without a script runs none.
    const Response page = read_response(send_request(port, "GET", "/v0/blueprint" + q, ""));
    const std::string& csp = page.headers.at("content-security-policy");
    CHECK(csp.find("script-src 'self' 'wasm-unsafe-eval';") != std::string::npos);
    CHECK(csp.find("connect-src 'self'") != std::string::npos);
    fs::remove_all(dir, ec);
}

TEST_CASE("api commands: the page policy names the hash of the script in the same answer and permits no other inline script") {
    // The first hash is a fixed value: printf 'run()' | openssl dgst -sha256 -binary | base64.
    std::vector<std::string> policies;
    for (const std::string script : {"run()", "run(2)", "first()\r\nsecond()"}) {
        CAPTURE(script);
        caliper_api::Options o;
        o.viewer_token = "api_viewer_token-0123456789abcdef";
        o.blueprint_page_html = "<!doctype html><title>Blueprint</title><script type=\"module\">" + script + "</script>";
        SessionApp app(o);
        const Response page = read_response(send_request(app.port(), "GET", "/v0/blueprint?token=" + o.viewer_token, ""));
        const std::string& policy = page.headers.at("content-security-policy");
        const size_t at = policy.find("script-src ");
        REQUIRE(at != std::string::npos);
        const std::string scripts = policy.substr(at, policy.find(';', at) - at);
        CHECK(scripts.find("unsafe-inline") == std::string::npos);
        const size_t open = page.body.find("module\">") + 8;
        std::string text = page.body.substr(open, page.body.find("</script>", open) - open);
        text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());   // a browser reads CRLF as LF
        const std::string hex = caliper_host::sha256_hex(text.data(), text.size());
        std::string digest;
        for (size_t i = 0; i < hex.size(); i += 2) digest += static_cast<char>(std::stoi(hex.substr(i, 2), nullptr, 16));
        CHECK(scripts == "script-src 'self' 'sha256-" + caliper_net::base64_encode(digest.data(), digest.size()) + "' 'wasm-unsafe-eval'");
        policies.push_back(scripts);
    }
    CHECK(policies[0] == "script-src 'self' 'sha256-AvyuiL0SD1mVY3NNxR+V2uo+lhk6RMFrytWmRt6CrJQ=' 'wasm-unsafe-eval'");
    CHECK(policies[0] != policies[1]);
}

TEST_CASE("api commands: a build without the views' files answers 404 for them") {
    caliper_api::Options o;
    o.viewer_token = "api_viewer_token-0123456789abcdef";
    o.blueprint_page_html = "<!doctype html><title>Blueprint</title>";
    SessionApp app(o);
    CHECK(read_response(send_request(app.port(), "GET", "/v0/blueprint/caliper-views-loader.js?token=" + o.viewer_token, "")).status ==
          404);
}

TEST_CASE("api commands: mcp and agent receive IDs before the person decides") {
    SessionApp app;
    const uint16_t port = app.port();
    save_one_instrument(port);

    // An MCP request leaves a card and releases its connection.
    const int held = send_command(port, "instrument.save", {{"overwrite", true}}, "mcp");
    const std::string id = approval_id(held);
    REQUIRE_FALSE(id.empty());
    CHECK(app.server->stats().commands_held == 0);
    const json snapshot = command(port, "events.wait", {{"snapshot", true}, {"kinds", {"approval"}}}, "api")["result"];
    REQUIRE(snapshot["events"].size() == 1);
    CHECK(snapshot["events"][0]["approval"] == id);
    CHECK(snapshot["events"][0]["state"] == "requested");
    // Meanwhile API v0, the stream, the table, approvals and other commands answer.
    CHECK(get(port, "/v0/info").status == 200);
    CHECK(get(port, "/v0/instruments").status == 200);
    CHECK(get(port, "/v0/commands").status == 200);
    const Response look = get(port, "/v0/approvals/" + id);
    REQUIRE(look.status == 200);
    CHECK(look.value() == json{{"approval", id}, {"state", "pending"}, {"name", "instrument.save"},
                               {"origin", "mcp"}, {"review", {{"diff", ""}, {"warnings", json::array()}}}});
    std::string why;
    CHECK_MESSAGE(viewer_handshake(port, &why), why);
    CHECK(command(port, "instrument.list", json::object(), "mcp")["result"]["instruments"].size() == 1);
    // Approved in the app, it runs and answers.
    CHECK(app.session->queue().approve(id).get().ok);
    const json changes = command(port, "events.wait",
                                 {{"cursor", snapshot["cursor"]}, {"session", snapshot["session"]},
                                  {"kinds", {"approval"}}, {"follow", true}}, "api")["result"];
    REQUIRE(changes["events"].size() == 1);
    CHECK(changes["events"][0]["approval"] == id);
    CHECK(changes["events"][0]["state"] == "allowed");
    const json env = decided_outcome(port, id, "mcp");
    INFO(env.dump());
    CHECK(env["ok"] == true);
    CHECK(env["result"]["id"] == "dash");
    CHECK(app.server->stats().commands_held == 0);
    CHECK(get(port, "/v0/approvals/" + id).value()["state"] == "decided");

    // Deleting a loader from agent: denied in the app.
    const int denied_fd = send_command(port, "loader.delete", {{"id", "nope"}}, "agent");
    const std::string id2 = approval_id(denied_fd);
    CHECK(app.session->queue().deny(id2).get().error.code == "command.denied");
    CHECK(error_code(decided_outcome(port, id2, "agent")) == "command.denied");
    CHECK(app.session->registry().pending_approvals().empty());
}

TEST_CASE("api commands: each connection reads and cancels only its own jobs and approvals") {
    SessionApp app;
    const uint16_t port = app.port();
    save_one_instrument(port);
    // Each pair has one origin and one client name. The second chat has the
    // new token that the app issues when the side chat starts again.
    caliper_test::McpConnection first(port, kMcpToken), second(port, kMcpToken);
    std::string own = first.token(), other = second.token();
    SUBCASE("two MCP connections") {}
    SUBCASE("an MCP connection and the shared token of the API file") { other = kMcpToken; }
    SUBCASE("a side chat and its restart") {
        own = app.server->issue_token("agent", "chat");
        other = app.server->issue_token("agent", "chat");
    }
    auto as = [&](const std::string& token, const std::string& name, const json& args) {
        const std::string body = args.dump();
        return read_response(send_request(port, "POST", "/v0/commands/" + name,
                                          "Authorization: Bearer " + token +
                                              "\r\nContent-Type: application/json\r\nContent-Length: " +
                                              std::to_string(body.size()) + "\r\n",
                                          body))
            .value();
    };

    const json receipt = as(own, "data.query", {{"sql", "SELECT 42 AS answer"}});
    REQUIRE_MESSAGE(receipt["ok"] == true, receipt.dump());
    const json job = receipt["result"]["job"];
    // The end is in the record when this follow returns.
    json answer = receipt;
    caliper_test::follow_command_job(answer, [&](const json& query) { return as(own, "events.wait", query).at("result"); });
    CHECK(answer["result"]["rows"] == json::array({json::array({42})}));
    // A replay of the ring and a snapshot of the record.
    for (const json& query : {json{{"job", job}}, json{{"job", job}, {"snapshot", true}}}) {
        const json mine = as(own, "events.wait", query)["result"]["events"].back();
        CHECK(mine["state"] == "done");
        CHECK(mine["result"] == answer["result"]);
        const json theirs = as(other, "events.wait", query)["result"]["events"].back();
        CHECK(theirs["state"] == "done");
        CHECK_FALSE(theirs.contains("result"));
    }
    CHECK(error_code(as(other, "job.cancel", {{"job", job}})) == "command.not_allowed");
    // The job has its end, thus its owner has nothing left to cancel.
    CHECK(as(own, "job.cancel", {{"job", job}})["result"]["requested"] == false);

    const json held = as(own, "instrument.save", {{"overwrite", true}});
    REQUIRE(error_code(held) == "command.needs_approval");
    const std::string card = held["error"]["approval"].get<std::string>();
    CHECK(error_code(as(other, "approval.cancel", {{"approval", card}})) == "command.not_allowed");
    CHECK(app.session->queue().deny(card).get().error.code == "command.denied");
    CHECK(error_code(as(other, "approval.result", {{"approval", card}})) == "command.not_allowed");
    CHECK(error_code(as(own, "approval.result", {{"approval", card}})["result"]["response"]) == "command.denied");
}

TEST_CASE("api commands: with review on, an agent's blueprint edit is held with its diff until the person approves") {
    SessionApp app;
    const uint16_t port = app.port();
    REQUIRE(command(port, "blueprint.new", {{"title", "Dash"}}, "mcp")["ok"] == true);
    caliper_test::on_drain(*app.session, [&] { app.session->set_review(caliper_builder::CommandOrigin::mcp, true); });

    const int held = send_command(port, "panel.create",
                                  {{"id", "note"}, {"primitive", "text"}, {"options", {{"text", "Hi"}}}}, "mcp");
    const std::string id = approval_id(held);
    REQUIRE_FALSE(id.empty());
    // The approval's state carries the change for the person's card: the
    // command, its origin and the diff of the blueprint's canonical text.
    const json look = get(port, "/v0/approvals/" + id).value();
    INFO(look.dump());
    CHECK(look["state"] == "pending");
    CHECK(look["name"] == "panel.create");
    CHECK(look["origin"] == "mcp");
    REQUIRE(look["review"].is_object());
    CHECK(look["review"]["diff"].get<std::string>().find("+id = \"note\"") != std::string::npos);
    CHECK(look["review"]["warnings"].is_array());
    // The open blueprint is unchanged while the edit waits.
    CHECK(command(port, "blueprint.get", json::object(), "api")["result"]["json"].value("panel", json::array()).empty());
    CHECK(app.session->queue().approve(id).get().ok);
    CHECK(decided_outcome(port, id, "mcp")["ok"] == true);
    CHECK(command(port, "blueprint.get", json::object(), "api")["result"]["json"]["panel"].size() == 1);
}

TEST_CASE("api commands: events.wait is a long poll that the server holds until a matching event comes") {
    SessionApp app;
    const uint16_t port = app.port();
    caliper_builder::EventRing& ring = app.session->events();
    // The call holds a thread of its own, so the frame thread keeps serving
    // other commands while it waits.
    std::future<Response> held = std::async(std::launch::async, [port] {
        return read_response(send_command(port, "events.wait", {{"kinds", {"pick"}}, {"follow", true}}, "mcp", "", ""));
    });
    while (ring.waiting(caliper_builder::EventKind::pick) == 0) std::this_thread::yield();
    CHECK(command(port, "blueprint.new", json::object(), "mcp")["ok"] == true);
    CHECK(held.wait_for(std::chrono::milliseconds(0)) == std::future_status::timeout);
    caliper_builder::Event pick;
    pick.kind = caliper_builder::EventKind::pick;
    pick.panel = "world";
    pick.fields = {{"entity", "modules"}, {"index", 1}};
    ring.push(std::move(pick));
    const Response r = held.get();
    REQUIRE(r.status == 200);
    const json env = r.value();
    INFO(env.dump());
    REQUIRE(env["ok"] == true);
    REQUIRE(env["result"]["events"].size() == 1);
    CHECK(env["result"]["events"][0]["kind"] == "pick");
    CHECK(env["result"]["events"][0]["panel"] == "world");
    CHECK(ring.waiting() == 0);
}

TEST_CASE("api commands: a request after the end of the session gets the closing answer and reads no session") {
    SessionApp app;
    const uint16_t port = app.port();
    const int waits = send_command(port, "events.wait", {{"kinds", {"session"}}, {"follow", true}});
    while (app.session->events().waiting(caliper_builder::EventKind::session) == 0) std::this_thread::yield();
    app.end_session();
    CHECK(get(port, "/v0/commands").status == 200);   // the table needs no session
    // No frame takes these requests. Only the stop of the server can answer them before their deadline.
    const int command = send_command(port, "blueprint.new", json::object());
    const int read = send_command(port, "events.wait", {{"kinds", {"session"}}, {"follow", true}});
    const int approval = send_request(port, "GET", "/v0/approvals/ap-1", bearer());
    while (app.server->stats().pending - app.server->stats().commands_held < 3) std::this_thread::yield();
    app.server->stop();
    for (const int fd : {command, read, approval}) {
        const Response r = read_response(fd);
        CHECK(r.status == 503);
        CHECK(r.body.find("the app is closing") != std::string::npos);
    }
    const json end = read_response(waits).value();
    REQUIRE_MESSAGE(end["ok"] == true, end.dump());
    CHECK(end["result"]["events"][0]["kind"] == "session");
}

TEST_CASE("api commands: a client that closes its waiting request gives the place back") {
    SessionApp app;
    const uint16_t port = app.port();
    REQUIRE(command(port, "blueprint.new", {{"title", "Dash"}})["ok"] == true);
    REQUIRE(command(port, "state.create", {{"id", "level"}, {"type", "number"}, {"default", 0.5}})["ok"] == true);
    open_browser_session(app);
    const auto must_wait = [&](int fd) {
        // The answer of a later command shows that the session has the waiting request.
        REQUIRE(command(port, "cursor.get", json::object())["ok"] == true);
        char byte = 0;
        REQUIRE(::recv(fd, &byte, 1, MSG_PEEK | MSG_DONTWAIT) < 0);
    };

    SUBCASE("events.wait") {
        caliper_builder::EventRing& ring = app.session->events();
        const json args = {{"kinds", {"pick"}}, {"follow", true}};
        for (std::size_t i = 0; i <= caliper_builder::kMaxEventWaits; ++i) {
            const int fd = send_command(port, "events.wait", args, "ui", "", "");
            while (ring.waiting(caliper_builder::EventKind::pick) == 0) std::this_thread::yield();
            must_wait(fd);
            // Some clients send a line end after the body. It belongs to no request.
            REQUIRE(::send(fd, "\r\n", 2, 0) == 2);
            ::close(fd);
            while (ring.waiting(caliper_builder::EventKind::pick) != 0) std::this_thread::yield();
        }
    }
    SUBCASE("page.snapshot") {
        const json known = command(port, "page.snapshot", json::object(), "ui")["result"]["frame_version"];
        const json args = {{"follow", true}, {"known_frame", known}};
        for (std::size_t i = 0; i <= caliper_api::Options().max_commands; ++i) {
            const int fd = send_command(port, "page.snapshot", args, "ui", "", "");
            must_wait(fd);
            ::close(fd);
        }
        const int held = send_command(port, "page.snapshot", args, "ui", "", "");
        must_wait(held);
        REQUIRE(command(port, "state.set", {{"id", "level"}, {"value", 0.75}})["ok"] == true);
        caliper_test::on_drain(*app.session, [&] { app.session->publish_frame(); });
        const json answer = read_response(held).value();
        REQUIRE(answer["ok"] == true);
        CHECK(answer["result"]["frame_version"] != known);
    }
}

TEST_CASE("api commands: an api call gets command.needs_approval at once and reads the outcome later") {
    SessionApp app;
    const uint16_t port = app.port();
    save_one_instrument(port);

    const json asked = command(port, "instrument.save", {{"overwrite", true}});
    CHECK(error_code(asked) == "command.needs_approval");
    const std::string id = asked["error"]["approval"].get<std::string>();
    REQUIRE_FALSE(id.empty());
    CHECK(app.server->stats().commands_held == 0);
    CHECK(get(port, "/v0/approvals/" + id).value() == json{{"approval", id}, {"state", "pending"},
                                                           {"name", "instrument.save"}, {"origin", "api"},
                                                           {"review", {{"diff", ""}, {"warnings", json::array()}}}});

    CHECK(app.session->queue().approve(id).get().ok);
    const json decided = get(port, "/v0/approvals/" + id).value();
    INFO(decided.dump());
    CHECK(decided["state"] == "decided");
    CHECK_FALSE(decided.contains("result"));
    const auto response = decided_outcome(port, id, "api");
    CHECK(response["ok"] == true);
    CHECK(response["result"]["id"] == "dash");

    CHECK(get(port, "/v0/approvals/ap-999").value() ==
          json{{"approval", "ap-999"}, {"state", "unknown"}});
    CHECK(get(port, "/v0/approvals/a%2Fb").status == 400);
}

TEST_CASE("api commands: MCP cancellation removes a command before the frame takes it") {
    SessionApp app;
    const fs::path file = app.root / "api.json";
    std::ofstream(file) << json{{"version", 1}, {"pid", ::getpid()}, {"port", app.port()},
                                {"token", kMcpToken}, {"url", app.server->base_url()}}.dump();
    fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace);
    caliper_builder::mcp::test::McpChild child({"--api-file", file.string()});
    REQUIRE(child.request("tools", "tools/list", json::object()).contains("result"));

    // Keep the frame in the drain until the hub releases the request.
    std::promise<void> entered, release;
    app.session->queue().post_reply([&entered, gate = release.get_future().share()] {
        entered.set_value();
        gate.wait();
    });
    entered.get_future().wait();
    child.send({{"jsonrpc", "2.0"}, {"id", "waiting"}, {"method", "tools/call"},
                {"params", {{"name", "catalog_list"}, {"arguments", json::object()},
                            {"_meta", caliper_builder::mcp::test::modern_meta()}}}});
    while (app.server->stats().pending == 0) std::this_thread::yield();
    child.send({{"jsonrpc", "2.0"}, {"method", "notifications/cancelled"}, {"params", {{"requestId", "waiting"}}}});
    while (app.server->stats().pending != 0) std::this_thread::yield();
    // Let the hub finish the tick that removed the request before we read its counters.
    REQUIRE(get(app.port(), "/v0/info").status == 200);
    CHECK(app.server->stats().timeouts == 0);
    release.set_value();
    CHECK(child.request("after", "ping", json::object()).contains("result"));
    CHECK(child.finish().success());
    for (const auto& m : child.notes) CHECK(m.value("id", json()) != "waiting");
}

TEST_CASE("api commands: caliper-mcp drives a session through the app's API server") {
    SessionApp app;
    const fs::path api_file = app.root / "api.json";
    {
        json f{{"version", 1},
               {"pid", (long long)::getpid()},
               {"port", app.port()},
               {"token", kMcpToken},   // as the app writes it: the mcp token
               {"url", app.server->base_url()},
               {"stream_url", app.server->stream_url()}};
        std::ofstream(api_file) << f.dump() << "\n";
        fs::permissions(api_file, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace);
    }
    caliper_builder::mcp::test::McpChild child({"--api-file", api_file.string()});
    const json tools = child.request("tools", "tools/list", json::object());
    REQUIRE(tools.contains("result"));
    CHECK(exposure_test::listed_names(tools["result"]["tools"]) == exposure_test::agent_tools());
    const json result = child.call("new", "blueprint_new", {{"title", "From MCP"}});
    INFO(result.dump());
    CHECK(result["isError"] == false);
    REQUIRE(app.session->open_blueprint().has_value());
    CHECK(app.session->open_blueprint()->blueprint.instrument.title == std::optional<std::string>("From MCP"));
    CHECK(child.finish().success());
    CHECK(child.all_err().find("the app's command table") != std::string::npos);
    CHECK(child.all_out().find(kMcpToken) == std::string::npos);
    CHECK(child.all_err().find(kMcpToken) == std::string::npos);
    // Its command ran from the origin of the file's token.
    CHECK(command(port_of(app), "history.list", json::object())["result"]["undo"][0]["origin"] == "mcp");
}

TEST_CASE("api commands: the origin is the token's, whatever X-Caliper-Origin claims, and an issued token can be "
          "revoked") {
    SessionApp app;
    const uint16_t port = app.port();
    caliper_test::on_drain(*app.session, [&] { app.session->set_review(caliper_builder::CommandOrigin::mcp, true); });
    caliper_test::on_drain(*app.session, [&] { app.session->set_review(caliper_builder::CommandOrigin::agent, true); });
    CHECK(command(port, "blueprint.new", {{"title", "Dash"}})["ok"] == true);
    const json note = {{"id", "note"}, {"primitive", "text"}, {"options", {{"text", "Hi"}}}};
    // An mcp or agent token, with no header or with a header that claims api,
    // ui or builder: the edit runs from the token's origin and waits for
    // review; the person denies it.
    struct Case {
        std::string token, origin, claim;
    };
    const std::vector<Case> cases = {{kMcpToken, "mcp", ""},
                                     {kMcpToken, "mcp", "X-Caliper-Origin: api\r\n"},
                                     {g_agent_token, "agent", ""},
                                     {g_agent_token, "agent", "X-Caliper-Origin: ui\r\n"},
                                     {g_agent_token, "agent", "X-Caliper-Origin: builder\r\n"}};
    for (const Case& c : cases) {
        INFO(c.origin << " " << c.claim);
        const std::string body = note.dump();
        const int fd = send_request(port, "POST", "/v0/commands/panel.create",
                                    "Authorization: Bearer " + c.token + "\r\nContent-Type: application/json\r\n" +
                                        "Content-Length: " + std::to_string(body.size()) + "\r\n" + c.claim,
                                    body);
        const std::string id = approval_id(fd);
        CHECK(app.pending_approval("panel.create", c.origin) == id);
        CHECK(app.session->queue().deny(id).get().error.code == "command.denied");
    }
    CHECK(app.session->open_blueprint()->blueprint.panels.empty());
    // The person's token runs the edit at once, as api.
    CHECK(command(port, "panel.create", note)["ok"] == true);

    // A revoked token, and one the server never issued, are 401.
    const std::string issued = app.server->issue_token("agent");
    CHECK(read_response(send_request(port, "GET", "/v0/info", "Authorization: Bearer " + issued + "\r\n")).status == 200);
    app.server->revoke_token(issued);
    CHECK(read_response(send_request(port, "GET", "/v0/info", "Authorization: Bearer " + issued + "\r\n")).status == 401);
    CHECK(read_response(send_request(port, "GET", "/v0/info", "Authorization: Bearer never_issued-token_0123456789\r\n"))
              .status == 401);
    // Only agent and mcp tokens are issued.
    CHECK(app.server->issue_token("api").empty());
    CHECK(app.server->issue_token("ui").empty());
}

TEST_CASE("api commands: an agent's mode follows its token's client, and no request sets a mode or a rule") {
    SessionApp app;
    const uint16_t port = app.port();
    caliper_test::on_drain(*app.session, [&] { app.session->set_review(caliper_builder::CommandOrigin::agent, true); });
    caliper_test::on_drain(*app.session, [&] { app.session->set_review(caliper_builder::CommandOrigin::mcp, true); });
    const std::string chat = app.server->issue_token("agent", "chat");
    const std::string widget = app.server->issue_token("agent", "widget");
    REQUIRE_FALSE(chat.empty());
    CHECK(app.server->issue_token("agent", "Chat!").empty());
    REQUIRE(command(port, "blueprint.new", json::object())["ok"] == true);   // the person's token
    auto post = [&](const std::string& token, const std::string& name, const json& args, const std::string& extra = {}) {
        const std::string body = args.dump();
        return send_request(port, "POST", "/v0/commands/" + name,
                            "Authorization: Bearer " + token + "\r\nContent-Type: application/json\r\nContent-Length: " +
                                std::to_string(body.size()) + "\r\n" + extra,
                            body);
    };
    const json text = {{"id", "a"}, {"primitive", "text"}, {"options", {{"text", "A"}}}};

    // The chat's token under Accept edits: the edit applies at once.
    REQUIRE(caliper_test::on_drain(*app.session, [&] { return app.session->set_agent_mode(caliper_builder::AgentPrincipal::chat, caliper_builder::AgentMode::accept_edits); }).ok());
    json env = read_response(post(chat, "panel.create", text)).value();
    INFO(env.dump());
    CHECK(env["ok"] == true);
    // The widget agent's token is not governed by it, even when the request claims the chat's client.
    json w = text;
    w["id"] = "b";
    const int held = post(widget, "panel.create", w, "X-Caliper-Client: chat\r\n");
    const std::string id = approval_id(held);
    CHECK(app.pending_approval("panel.create", "agent") == id);
    REQUIRE_FALSE(id.empty());
    CHECK(app.session->queue().deny(id).get().error.code == "command.denied");
    // An argument cannot name a client either: the schema refuses it.
    json named = text;
    named["id"] = "c";
    named["client"] = "chat";
    CHECK(error_code(read_response(post(widget, "panel.create", named)).value()) == "command.invalid_args");

    // mcp clients under Read only: refused with the plain message.
    REQUIRE(caliper_test::on_drain(*app.session, [&] { return app.session->set_agent_mode(caliper_builder::AgentPrincipal::mcp, caliper_builder::AgentMode::read_only); }).ok());
    env = command(port, "panel.remove", {{"id", "a"}}, "mcp");
    CHECK(error_code(env) == "command.denied");
    CHECK(env["error"]["message"].get<std::string>().find("Read only") != std::string::npos);

    // No command and no endpoint sets a mode or a rule, for any token.
    for (const std::string& token : {chat, widget, kMcpToken, kToken}) {
        CHECK(error_code(read_response(post(token, "permissions.set", {{"mode", "allow_all"}})).value()) ==
              "command.unknown");
        CHECK(read_response(send_request(port, "GET", "/v0/permissions", "Authorization: Bearer " + token + "\r\n"))
                  .status == 404);
    }
    CHECK(app.session->agent_mode(caliper_builder::AgentPrincipal::chat) == caliper_builder::AgentMode::accept_edits);
    CHECK(app.session->agent_mode(caliper_builder::AgentPrincipal::mcp) == caliper_builder::AgentMode::read_only);
    CHECK(app.session->saved_agent_rules().empty());
}

TEST_CASE("api commands: a saved Allow all of mcp applies at launch, and no request widens or sets a mode") {
    SessionApp app(caliper_api::Options(), R"({"version": 1, "modes": {"chat": "ask", "mcp": "allow_all"}, "rules": []})");
    const uint16_t port = app.port();
    REQUIRE(app.session->permission_problems().empty());
    REQUIRE(app.session->agent_mode(caliper_builder::AgentPrincipal::mcp) == caliper_builder::AgentMode::allow_all);
    caliper_test::on_drain(*app.session, [&] { app.session->set_review(caliper_builder::CommandOrigin::agent, true); });
    caliper_test::on_drain(*app.session, [&] { app.session->set_review(caliper_builder::CommandOrigin::mcp, true); });
    const std::string chat = app.server->issue_token("agent", "chat");
    const std::string widget = app.server->issue_token("agent", "widget");
    auto post = [&](const std::string& token, const std::string& method, const std::string& path, const json& args) {
        const std::string body = args.dump();
        return read_response(send_request(port, method, path,
                                          "Authorization: Bearer " + token +
                                              "\r\nContent-Type: application/json\r\nContent-Length: " +
                                              std::to_string(body.size()) + "\r\n",
                                          body));
    };
    // mcp: an edit that review would hold runs at once, and the overwrite of a
    // saved instrument still waits for the person.
    save_one_instrument(port);
    const json text = {{"id", "a"}, {"primitive", "text"}, {"options", {{"text", "A"}}}};
    CHECK(command(port, "panel.create", text, "mcp")["ok"] == true);
    const int held = send_request(port, "POST", "/v0/commands/instrument.save",
                                  "Authorization: Bearer " + std::string(kMcpToken) +
                                      "\r\nContent-Type: application/json\r\nContent-Length: 18\r\n",
                                  R"({"overwrite":true})");
    const std::string id = approval_id(held);
    REQUIRE_FALSE(id.empty());
    CHECK(app.session->queue().deny(id).get().error.code == "command.denied");
    // The chat's agent is in Ask: its edit is held.
    json b = text;
    b["id"] = "b";
    const int asked = send_request(port, "POST", "/v0/commands/panel.create",
                                   "Authorization: Bearer " + chat + "\r\nContent-Type: application/json\r\nContent-Length: " +
                                       std::to_string(b.dump().size()) + "\r\n",
                                   b.dump());
    const std::string chat_id = approval_id(asked);
    CHECK(app.pending_approval("panel.create", "agent") == chat_id);
    CHECK(app.session->queue().deny(chat_id).get().error.code == "command.denied");

    // No command and no endpoint sets or widens a mode, for any token: the
    // chat's agent's, the widget agent's, mcp's, the person's api token and
    // the viewer's.
    const std::string viewer = app.server->issue_token("viewer");
    std::vector<std::string> tokens = {chat, widget, kMcpToken, kToken};
    if (!viewer.empty()) tokens.push_back(viewer);
    for (const std::string& token : tokens) {
        for (const char* name : {"permissions.set", "settings.set", "agent.set_mode", "permissions.allow_all"})
            CHECK(error_code(post(token, "POST", std::string("/v0/commands/") + name,
                                  {{"who", "chat"}, {"mode", "allow_all"}})
                                 .value()) == "command.unknown");
        for (const char* path : {"/v0/permissions", "/v0/settings", "/v0/agent-permissions", "/v0/modes"}) {
            INFO(path);
            // No such endpoint; with a body, the server refuses it before reading it.
            CHECK(read_response(send_request(port, "POST", path,
                                             "Authorization: Bearer " + token + "\r\nContent-Length: 0\r\n"))
                      .status == 404);
            for (const char* method : {"POST", "PUT"}) {
                const int status = post(token, method, path, {{"chat", "allow_all"}}).status;
                CHECK((status == 404 || status == 413));
            }
        }
    }
    CHECK(app.session->agent_mode(caliper_builder::AgentPrincipal::chat) == caliper_builder::AgentMode::ask);
    CHECK(app.session->agent_mode(caliper_builder::AgentPrincipal::mcp) == caliper_builder::AgentMode::allow_all);
    CHECK(read_response(send_request(port, "GET", "/v0/info", "Authorization: Bearer " + std::string(kToken) + "\r\n"))
              .status == 200);
}

// The launch of an instrument library follows the rule of run.start, whichever
// request asks for it: a card in Ask and Accept edits that no rule removes, a
// refusal in Read only, and a direct run in Allow all.
TEST_CASE("api commands: the launch of an instrument library asks the person, through its route and as a command") {
    namespace cb = caliper_builder;
    // The saved rule for app.launch stays in the file and never applies.
    SessionApp app(caliper_api::Options(), R"({"version": 1, "rules": [{"agent": "mcp", "command": "app.launch"}]})");
    const uint16_t port = app.port();
    cb::Session& session = *app.session;
    const std::string library = (app.root / "libviewer.so").string();
    std::ofstream(library) << "first build";
    const auto host = std::make_shared<caliper_test::LibraryHost>(library);
    const auto on_frame = [&](auto&& change) { return caliper_test::on_drain(session, change); };
    on_frame([&] { session.set_host(host); });
    REQUIRE(session.permission_problems().empty());
    REQUIRE(session.saved_agent_rules().size() == 1);
    const auto starts = [&] { return on_frame([&] { return host->starts; }); };
    const auto close_page = [&] { on_frame([&] { host->open = false; }); };
    const std::string id = host->kId;

    // One launch: the result, or the refusal with its code and approval ID.
    struct Answer {
        json result, error;
        std::string code() const { return error.is_object() ? error.value("code", std::string()) : std::string(); }
        std::string approval() const { return error.is_object() ? error.value("approval", std::string()) : std::string(); }
    };
    const auto by_command = [&](const std::string& instrument, const std::string& origin) {
        const json env = command(port, "app.launch", {{"id", instrument}}, origin);
        return Answer{env.value("result", json()), env.value("error", json())};
    };
    const auto by_route = [&](const std::string& instrument, const std::string& origin) {
        const Response r = read_response(
            send_request(port, "POST", "/v0/instruments/" + instrument + "/launch", bearer(origin)));
        const json body = r.value();
        if (r.status == 200) return Answer{body, json()};
        CHECK(r.status == (body.value("code", std::string()) == "app.instrument_not_found" ? 404 : 409));
        CHECK_FALSE(body.value("error", std::string()).empty());
        return Answer{json(), body};
    };
    const std::vector<std::pair<const char*, std::function<Answer(const std::string&, const std::string&)>>> ways{
        {"the route", by_route}, {"the command", by_command}};

    for (const auto& [way, launch] : ways) {
        CAPTURE(way);
        for (const cb::AgentMode mode :
             {cb::AgentMode::ask, cb::AgentMode::accept_edits, cb::AgentMode::read_only, cb::AgentMode::allow_all}) {
            CAPTURE(cb::agent_mode_name(mode));
            REQUIRE(on_frame([&] { return session.set_agent_mode(cb::AgentPrincipal::mcp, mode); }).ok());
            const int before = starts();
            if (mode == cb::AgentMode::allow_all) {
                CHECK(launch(id, "mcp").result["status"] == "ACTIVE");
                CHECK(starts() == before + 1);
                close_page();
                continue;
            }
            if (mode == cb::AgentMode::read_only) {
                CHECK(launch(id, "mcp").code() == "command.denied");
                CHECK(session.registry().pending_approvals().empty());
                CHECK(starts() == before);
                continue;
            }
            const Answer held = launch(id, "mcp");
            REQUIRE(held.code() == "command.needs_approval");
            CHECK(starts() == before);
            // The card names the library, and offers no rule.
            const auto pending = session.registry().pending_approvals();
            REQUIRE(pending.size() == 1);
            CHECK(pending[0].approval == held.approval());
            CHECK(pending[0].review == json{{"library", library}});
            CHECK_FALSE(session.approval_offers_rules(pending[0].invocation));
            CHECK(on_frame([&] { return session.allow_always(pending[0].invocation, cb::RuleScope::session); }).code ==
                  "permissions.no_rule");
            CHECK(session.queue().approve(held.approval()).get().ok);
            CHECK(starts() == before + 1);
            // The page shows the instrument now, so a launch starts no code and needs no card.
            CHECK(launch(id, "mcp").result["already_open"] == true);
            close_page();
            const Answer refused = launch(id, "mcp");
            REQUIRE(refused.code() == "command.needs_approval");
            CHECK(session.queue().deny(refused.approval()).get().error.code == "command.denied");
            // An approval holds for the file that the card showed. After a new build it asks again.
            const Answer stale = launch(id, "mcp");
            REQUIRE(stale.code() == "command.needs_approval");
            std::ofstream(library, std::ios::app) << ", the next build";
            const cb::CommandResult again = session.queue().approve(stale.approval()).get();
            REQUIRE(again.error.code == "command.needs_approval");
            CHECK(again.approval != stale.approval());
            CHECK(session.queue().deny(again.approval).get().error.code == "command.denied");
            CHECK(starts() == before + 1);
        }
        // The widget agent and the person's own scripts have no mode, and they ask too.
        for (const char* origin : {"agent", ""}) {
            CAPTURE(origin);
            const Answer held = launch(id, origin);
            REQUIRE(held.code() == "command.needs_approval");
            CHECK(session.queue().deny(held.approval()).get().error.code == "command.denied");
        }
        // An unknown instrument starts nothing, so the answer comes at once.
        REQUIRE(on_frame([&] { return session.set_agent_mode(cb::AgentPrincipal::mcp, cb::AgentMode::ask); }).ok());
        CHECK(launch("com.example.missing", "mcp").code() == "app.instrument_not_found");
        CHECK(session.registry().pending_approvals().empty());
    }
    on_frame([&] { session.set_host(nullptr); });
}

TEST_CASE("api commands: run.fork refuses over HTTP and caliper-mcp without raising a card or starting a run") {
    constexpr const char* kExpectedCode = "run.fork_unavailable";
    constexpr const char* kExpectedMessage =
        "Caliper cannot fork a run.";

    StartRecorder runner;
    SessionApp app;
    caliper_builder::RunEntry parent;
    parent.id = "train-1";
    parent.state = "running";
    parent.script = "scripts/train.py";
    runner.runs.push_back(parent);
    caliper_test::on_drain(*app.session, [&] { app.session->set_model_runner(&runner); });
    const uint16_t port = app.port();
    open_browser_session(app);

    const json fork_args{{"run", "train-1"}, {"params", json::array({{{"name", "lr"}, {"value", 0.001}}})}};

    // HTTP callers: api, ui (browser session), and mcp tokens.
    for (const char* origin : {"api", "ui", "mcp"}) {
        CAPTURE(origin);
        const json env = command(port, "run.fork", fork_args, origin);
        INFO(env.dump());
        CHECK(env["ok"] == false);
        CHECK(error_code(env) == kExpectedCode);
        CHECK(env["error"]["message"] == kExpectedMessage);
        CHECK(app.session->registry().pending_approvals().empty());
        CHECK(runner.started() == 0);
        CHECK(runner.forked() == 0);
    }

    // MCP caller: real caliper-mcp process calling run_fork over stdio JSON-RPC.
    const fs::path api_file = app.root / "api-fork.json";
    {
        json f{{"version", 1},
               {"pid", (long long)::getpid()},
               {"port", port},
               {"token", kMcpToken},
               {"url", app.server->base_url()},
               {"stream_url", app.server->stream_url()}};
        std::ofstream(api_file) << f.dump() << "\n";
        fs::permissions(api_file, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace);
    }
    caliper_builder::mcp::test::McpChild child({"--api-file", api_file.string()});
    const json tools = child.request("tools", "tools/list", json::object());
    REQUIRE(tools.contains("result"));
    bool listed = false;
    for (const auto& t : tools["result"]["tools"])
        if (t["name"] == "run_fork") listed = true;
    CHECK(listed);

    const json mcp_result = child.call("fork", "run_fork", fork_args);
    INFO(mcp_result.dump());
    CHECK(mcp_result["isError"] == true);
    const json mcp_err = json::parse(mcp_result["content"][0]["text"].get<std::string>())["error"];
    CHECK(mcp_err["code"] == kExpectedCode);
    CHECK(mcp_err["message"] == kExpectedMessage);
    CHECK(child.finish().success());

    CHECK(app.session->registry().pending_approvals().empty());
    CHECK(runner.started() == 0);
    CHECK(runner.forked() == 0);
    caliper_test::on_drain(*app.session, [&] { app.session->set_model_runner(nullptr); });
}
