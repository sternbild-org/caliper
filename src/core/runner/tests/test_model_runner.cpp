// Tests of the model runner (src/core/runner/model_runner.h,
// design/hosted-runs.md): the child processes, the stream links, and managed
// runs of the stand-in script tests/stand_in_run.py, which follows the
// process contract with Caliper LIB: a start, the run sources, the run
// control through the runner's connection, a fork from a checkpoint with a
// lower learning rate whose loss continues from its parent's, a stop of both,
// a start that writes no link, a stop of a fork that waits for its
// checkpoint, a script that ends with another code than 0 during a stop
// (failed) and one that the runner ends after the limit (stopped), a script
// that a signal ends, a fork whose parent exits just after its checkpoint
// reply, the end of the child's whole process group, the size limit and the
// mode of output.log and child exit. PassGate fixes the order of the
// runner's passes and the child's publications when both threads can act.
#include "support/builder/format_checks.h"
#include "protocol/base/app_paths.h"
#include "protocol/caliper_codes.gen.h"
#include "protocol/env_gen.h"
#include "core/runner/probe_history_series.h"
#include "core/commands/sha256.h"
#include "core/platform/child_process.h"
#include "core/runner/model_runner.h"
#include "core/runner/run_connection.h"
#include "protocol/net/wire.h"
#include "protocol/net/ws.h"
#include "protocol/net/ws_server.h"
#include "../../../../tests/support/probe_metadata.h"
#include "../../../../tests/support/intervention_metadata.h"

#include <core/session/events.h>
#include <core/session/session.h>
#include <core/commands/command_table.h>
#include <core/commands/schema.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <mutex>
#include <optional>
#include <sstream>
#include <thread>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include "protocol/net/tests/socket_reset.h"
#include <signal.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "../../../../tests/support/platform/test_proc_posix.h"
#include "../../../../tests/support/test_wait.h"

namespace cb = caliper_builder;
namespace cr = caliper_runner;
namespace fs = std::filesystem;
using nlohmann::json;

TEST_CASE("runner: native interpretation validation and protocol errors need no model") {
    namespace wire = caliper_net::wire;
    caliper_net::Server server;
    std::string why;
    REQUIRE(server.listen(0, &why));
    cr::RunConnection connection;
    REQUIRE(connection.open("ws://127.0.0.1:" + std::to_string(server.port()) +
        "/v3/stream?token=native_fixture_0123456789", &why));
    caliper_net::ConnId peer = 0;
    std::uint32_t pong = 0;
    bool closure_announced = false;
    std::vector<wire::Control> received;
    const auto send = [&](const wire::Message& message) {
        std::vector<std::uint8_t> bytes;
        REQUIRE(wire::encode(message, &bytes));
        REQUIRE(server.send(peer, bytes.data(), bytes.size()));
    };
    const auto pump = [&] {
        const auto state_before = connection.state();
        const bool first_change = connection.poll(0);
        for (auto& event : server.poll(0)) {
            if (event.type == caliper_net::Event::Type::Request) REQUIRE(server.accept(event.conn));
            if (event.type != caliper_net::Event::Type::Message) continue;
            peer = event.conn;
            wire::Message message;
            REQUIRE(wire::decode(event.data.data(), event.data.size(), &message).ok());
            if (std::holds_alternative<wire::Hello>(message)) {
                wire::Welcome welcome;
                welcome.role = CALIPER_NET_ROLE_PRODUCER;
                welcome.session = wire::Identity{"native-fixture", "fixture.py", 1, 1}.to_json();
                welcome.capabilities = {CALIPER_NET_CAP_INTERPRETATION, CALIPER_NET_CAP_CONTROLS};
                welcome.control = true;
                send(welcome);
            } else if (auto* control = std::get_if<wire::Control>(&message)) received.push_back(*control);
            else if (auto* reply = std::get_if<wire::Pong>(&message)) pong = reply->nonce;
        }
        const bool last_change = connection.poll(0);
        if (state_before != cr::RunConnection::State::closed && connection.state() == cr::RunConnection::State::closed)
            closure_announced = first_change || last_change;
    };
    const auto until = [&](const std::function<bool()>& ready) {
        while (!ready()) pump();
    };
    until([&] { return !connection.session().empty(); });
    CHECK(connection.send_control(CALIPER_NET_OP_SET, "prompt", json(std::string("\xc3\x28", 2)), 0, &why) == 0);
    CHECK(why.find("UTF-8") != std::string::npos);
    const auto raw_reply = [&](const caliper_net::Json& meta) {
        std::vector<std::uint8_t> bytes;
        REQUIRE(wire::encode_frame(CALIPER_NET_MSG_CONTROL_REPLY, meta, {}, &bytes));
        REQUIRE(server.send(peer, bytes.data(), bytes.size()));
    };
    std::string prompt;
    for (unsigned i = 0; i < 2048; ++i) prompt += "\xc3\xa9";
    for (const auto& invalid : {std::string("a\0b", 3), prompt + "\xc3\xa9", std::string("\xc3\x28", 2)}) {
        const auto result = connection.interpret("trace.run", {{"prompt", invalid}}, 0);
        REQUIRE(result.contains("error"));
        CHECK(result["error"]["code"] == "interpret.refused");
        CHECK(result["error"]["message"].get<std::string>().size() <= CALIPER_NET_TEXT_MAX);
    }
    const auto queued = connection.interpret("trace.run", {{"prompt", prompt}}, 0);
    REQUIRE(queued.contains("request_id"));
    const auto id = queued["request_id"].get<std::uint32_t>();
    CHECK(connection.interpret("trace.run", json::object(), id + 1)["error"]["code"] == "interpret.unknown_request");
    CHECK(connection.interpret("trace.validate", json::object(), id)["error"]["code"] == "interpret.unknown_request");
    CHECK(connection.interpret("trace.run", {{"prompt", "new"}}, id)["error"]["code"] == "command.invalid_args");
    until([&] { return !received.empty(); });
    REQUIRE(received.size() == 1);
    CHECK(received.front().request_id == id);
    CHECK(received.front().interpretation.find("params")->find("prompt")->as_string() == prompt);
    std::size_t expected_received = 1;
    SUBCASE("text parameters require the producer capability") {
        expected_received = 3;
        wire::Controls controls;
        controls.run = caliper_net::Json::object();
        controls.run.set("state", "running");
        controls.run.set("step", 1);
        auto parameter = caliper_net::Json::object();
        parameter.set("name", "prompt");
        parameter.set("type", "text");
        parameter.set("value", "initial");
        controls.params.push(parameter);
        send(controls);
        until([&] { return !connection.controls().is_null(); });
        for (const auto& value : {std::string("short"), std::string(), prompt}) {
            CHECK(connection.send_control("set", "prompt", value, 0, &why) == 0);
            CHECK(why.find("text_params") != std::string::npos);
        }
        const auto choice = connection.send_control("set", "choice", "line\n\tbreak", 0, &why);
        REQUIRE(choice != 0);
        until([&] { return received.size() == 2; });
        wire::Welcome welcome;
        welcome.role = CALIPER_NET_ROLE_PRODUCER;
        welcome.session = wire::Identity{"native-fixture", "fixture.py", 1, 1}.to_json();
        welcome.capabilities = {CALIPER_NET_CAP_INTERPRETATION, CALIPER_NET_CAP_CONTROLS, CALIPER_NET_CAP_TEXT_PARAMS};
        welcome.control = true;
        send(welcome);
        send(wire::Ping{19});
        until([&] { return pong == 19; });
        REQUIRE(connection.send_control("set", "prompt", prompt, 0, &why) != 0);
        until([&] { return received.size() == 3; });
        CHECK(received.back().value.as_string() == prompt);
        wire::Error error;
        error.in_reply_to = CALIPER_NET_MSG_CONTROL;
        error.request_id = id;
        error.code = CALIPER_NET_ERR_BAD_REQUEST;
        error.message = "The fixture ended this request.";
        send(error);
    }
    SUBCASE("a session that refuses control changes nothing") {
        wire::Controls controls;
        controls.run.set("state", "running");
        controls.control = false;
        CHECK(connection.control_allowed());
        send(controls);
        send(wire::Ping{20});
        until([&] { return pong == 20; });
        CHECK_FALSE(connection.control_allowed());
        CHECK(connection.interpret("trace.validate", {{"prompt", prompt}}, 0)["error"]["code"] == "run.control_not_allowed");
        controls.control.reset();
        send(controls);
        send(wire::Ping{21});
        until([&] { return pong == 21; });
        CHECK(connection.control_allowed());
        wire::Error error;
        error.in_reply_to = CALIPER_NET_MSG_CONTROL;
        error.request_id = id;
        error.code = CALIPER_NET_ERR_BAD_REQUEST;
        error.message = "The fixture ended this request.";
        send(error);
    }
    SUBCASE("CONTROL ERROR") {
        wire::Error error;
        error.in_reply_to = CALIPER_NET_MSG_CONTROL;
        error.request_id = id;
        error.code = CALIPER_NET_ERR_BAD_REQUEST;
        error.message = "The fixture refused this request.";
        send(error);
    }
    SUBCASE("malformed CONTROL_REPLY") {
        auto meta = caliper_net::Json::object();
        meta.set("request_id", id); meta.set("op", "interpret"); meta.set("status", "ok");
        raw_reply(meta);
    }
    SUBCASE("malformed CONTROL_REPLY without an operation") {
        auto meta = caliper_net::Json::object();
        meta.set("request_id", id); meta.set("status", "ok");
        raw_reply(meta);
    }
    SUBCASE("malformed CONTROL_REPLY with a non-string operation") {
        auto meta = caliper_net::Json::object();
        meta.set("request_id", id); meta.set("op", 7); meta.set("status", "ok");
        raw_reply(meta);
    }
    SUBCASE("malformed CONTROL_REPLY with an empty operation") {
        auto meta = caliper_net::Json::object();
        meta.set("request_id", id); meta.set("op", ""); meta.set("status", "ok");
        raw_reply(meta);
    }
    SUBCASE("malformed CONTROL_REPLY without a usable request ID") {
        auto meta = caliper_net::Json::object();
        meta.set("request_id", "invalid"); meta.set("op", "interpret"); meta.set("status", "ok");
        raw_reply(meta);
    }
    SUBCASE("unrelated errors preserve the pending request") {
        for (const auto& request : {caliper_net::Json(id + 100), caliper_net::Json("invalid"), caliper_net::Json()}) {
            auto meta = caliper_net::Json::object();
            if (!request.is_null()) meta.set("request_id", request);
            meta.set("status", "invalid");
            raw_reply(meta);
        }
        for (const auto* op : {"set", "run", "pause", "intervene"}) {
            for (const auto& request : {caliper_net::Json(id), caliper_net::Json("invalid"), caliper_net::Json()}) {
                auto meta = caliper_net::Json::object();
                if (!request.is_null()) meta.set("request_id", request);
                meta.set("op", op); meta.set("status", "invalid");
                raw_reply(meta);
            }
        }
        wire::Error error;
        error.code = CALIPER_NET_ERR_BAD_REQUEST;
        error.message = "The fixture refused an unrelated message.";
        send(error);
        error.in_reply_to = CALIPER_NET_MSG_CONTROL;
        send(error);
        error.request_id = id;
        error.sub = 1;
        send(error);
        send(wire::Ping{17});
        until([&] { return pong == 17; });
        CHECK(connection.interpret("trace.run", json::object(), id) == queued);
        error.sub.reset();
        send(error);
    }
    SUBCASE("BYE ends pending queries before the socket closes") {
        send(wire::Bye{CALIPER_NET_BYE_NORMAL, "The fixture ended."});
        until([&] { return connection.state() == cr::RunConnection::State::closed; });
        CHECK(closure_announced);
        CHECK(connection.interpret("trace.run", json::object(), id)["error"]["code"] == "run.not_attached");
        return;
    }
    until([&] { return connection.interpret("trace.run", json::object(), id).contains("error"); });
    const auto final = connection.interpret("trace.run", json::object(), id);
    CHECK(final["error"]["code"] == CALIPER_NET_ERR_BAD_REQUEST);
    wire::ControlReply late;
    late.request_id = id; late.op = CALIPER_NET_OP_INTERPRET; late.status = "queued";
    send(late);
    pump();
    CHECK(connection.interpret("trace.run", json::object(), id) == final);
    connection.close();
    CHECK(connection.interpret("trace.status", json::object(), 0)["error"]["code"] == "run.not_attached");
    REQUIRE(connection.open("ws://127.0.0.1:" + std::to_string(server.port()) +
        "/v3/stream?token=native_fixture_0123456789", &why));
    until([&] { return connection.interpret("trace.run", json::object(), id).value("error", json::object())
        .value("code", std::string()) == "interpret.unknown_request"; });
    CHECK(received.size() == expected_received);
}

namespace {

std::string fresh_dir(const std::string& name) {
    const char* root = std::getenv(caliper_env::kRunnerTestTmp);
    const fs::path p = fs::path(root && *root ? root : CALIPER_RUNNER_TEST_TMP) / name;
    std::error_code ec;
    fs::remove_all(p, ec);
    fs::create_directories(p);
    return fs::canonical(p).u8string();
}

std::string read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// A workspace with the stand-in script, and the Python that runs it.
struct Workspace {
    std::string ws;
    std::string python = CALIPER_RUNNER_TEST_PYTHON;
    explicit Workspace(const std::string& name) {
        ws = fresh_dir(name);
        fs::create_directories(ws + "/scripts");
        fs::copy_file(CALIPER_RUNNER_STAND_IN, ws + "/scripts/stand_in_run.py");
        // The children import Caliper LIB from this checkout.
        setenv("PYTHONPATH", CALIPER_RUNNER_PYTHONPATH, 1);
    }
    cb::RunStartRequest start(std::vector<std::string> args, json params = json::object(), std::string id = {}) const {
        cb::RunStartRequest r;
        r.script_path = ws + "/scripts/stand_in_run.py";
        r.script = "scripts/stand_in_run.py";
        r.args = std::move(args);
        r.params = std::move(params);
        r.id = std::move(id);
        return r;
    }
};

// A sink that keeps the events.
struct Events final : cb::EventSink {
    std::mutex m;
    std::vector<cb::Event> events;
    std::uint64_t push(cb::Event e) override {
        std::lock_guard<std::mutex> lock(m);
        events.push_back(std::move(e));
        return events.size();
    }
    std::vector<std::string> states(const std::string& run) {
        std::lock_guard<std::mutex> lock(m);
        std::vector<std::string> out;
        for (const auto& e : events)
            if (e.fields.value("run", std::string()) == run) out.push_back(e.fields.value("state", std::string()));
        return out;
    }
};

const cb::RunEntry* find(const std::vector<cb::RunEntry>& runs, const std::string& id) {
    for (const auto& e : runs)
        if (e.id == id) return &e;
    return nullptr;
}

auto state_is(const std::string& id, const std::string& state) {
    return [id, state](const std::vector<cb::RunEntry>& runs) {
        const cb::RunEntry* e = find(runs, id);
        return e && e->state == state;
    };
}

// Waits for a run without a limit of time. False when the run ended in another state, because no change follows its end.
bool reaches(cr::ModelRunner& runner, const std::string& id, const std::string& state) {
    bool reached = false;
    runner.wait_for([&](const std::vector<cb::RunEntry>& runs) {
        const cb::RunEntry* e = find(runs, id);
        reached = e && e->state == state;
        return reached || !e || e->state == "exited" || e->state == "failed";
    });
    return reached;
}

// The values of a run source, or none.
std::vector<float> values_of(cr::ModelRunner& runner, const std::string& id) {
    cb::ServedData d = runner.data_source()->read(id, cb::ServedRequest());
    std::vector<float> out;
    if (d.error || !d.tensor.valid()) return out;
    for (std::uint64_t i = 0; i < d.tensor.numel(); ++i) out.push_back(static_cast<float>(d.tensor.element(i)));
    return out;
}

// Holds the runner's passes (ModelRunner::Options::before_pass): from the
// pass close_at on, the runner's thread waits before each pass until open()
// or step(). Declare it before the runner, so that it outlives the runner's
// thread.
struct PassGate {
    std::mutex m;
    std::condition_variable cv;
    std::uint64_t passes = 0;
    std::uint64_t close_at = 0;   // 0: open
    std::uint64_t holds = 0;      // how often the runner's thread began to wait
    void before_pass() {
        std::unique_lock<std::mutex> lock(m);
        ++passes;
        if (close_at == 0 || passes < close_at) return;
        ++holds;
        cv.notify_all();
        cv.wait(lock, [&] { return close_at == 0 || passes < close_at; });
    }
    // Hold at the next pass. From a hold this advances exactly one pass.
    void hold_next() {
        std::unique_lock<std::mutex> lock(m);
        const std::uint64_t before = holds;
        close_at = passes + 1;
        cv.notify_all();
        cv.wait(lock, [&] { return holds > before; });
    }
    void open() {
        std::lock_guard<std::mutex> lock(m);
        close_at = 0;
        cv.notify_all();
    }
};

}  // namespace

TEST_CASE("runner: a child process writes its output to the file and reports its exit code") {
    const std::string dir = fresh_dir("child");
    cr::ChildSpec spec;
    spec.program = "/bin/sh";
    spec.args = {"-c", "echo out; echo err 1>&2; echo \"$RUNNER_TEST_VALUE\"; pwd; exit 3"};
    spec.env = {{"RUNNER_TEST_VALUE", "from the runner"}, {"PATH", "/usr/bin:/bin"}};
    spec.cwd = dir;
    spec.output = dir + "/output.log";
    std::string err;
    auto child = cr::start_child(spec, &err);
    REQUIRE_MESSAGE(child, err);
    std::int64_t code = 0;
    REQUIRE(child->wait(&code));
    CHECK(code == 3);
    const std::string out = read_file(spec.output);
    CHECK(out.find("out\n") != std::string::npos);
    CHECK(out.find("err\n") != std::string::npos);
    CHECK(out.find("from the runner\n") != std::string::npos);
    CHECK(out.find(dir) != std::string::npos);
    // Only the person who runs the app reads the output.
    CHECK((fs::status(spec.output).permissions() & fs::perms::all) == (fs::perms::owner_read | fs::perms::owner_write));
    // Once ended, the process id is never used again.
    child->kill();
    CHECK(child->poll(&code));

    // A child that runs on ends at the request to end, as a signal.
    spec.args = {"-c", "kill -STOP $$"};
    auto sleeper = cr::start_child(spec, &err);
    REQUIRE_MESSAGE(sleeper, err);
    REQUIRE(wait_for_child_stop(sleeper->pid()));
    CHECK_FALSE(sleeper->poll(&code));
    sleeper->terminate();
    REQUIRE(::kill(sleeper->pid(), SIGCONT) == 0);
    REQUIRE(sleeper->wait(&code));
    CHECK(code == -SIGTERM);

    spec.program = dir + "/missing";
    CHECK_FALSE(cr::start_child(spec, &err));
    CHECK(err.find("could not start") != std::string::npos);
}

TEST_CASE("runner: terminate reaches the interpreter in a launcher's process group") {
    cr::ChildSpec spec;
    spec.program = CALIPER_RUNNER_TEST_PYTHON;
    if (spec.program.empty()) spec.program = "python3";
    spec.env = cr::current_environment();
    spec.output = fresh_dir("child-group") + "/output.log";
    // The interpreter stops its parent when it can receive SIGTERM. The
    // parent stays alive to collect the interpreter's actual exit status.
    spec.args = {"-I", "-c", R"(
import os, signal
signal.signal(signal.SIGTERM, signal.SIG_IGN)
child = os.fork()
if not child:
    signal.signal(signal.SIGTERM, signal.SIG_DFL)
    os.kill(os.getppid(), signal.SIGSTOP)
    signal.pause()
    os._exit(1)
_, status = os.waitpid(child, 0)
os._exit(0 if os.waitstatus_to_exitcode(status) == -signal.SIGTERM else 1)
)"};
    std::string err;
    auto launcher = cr::start_child(spec, &err);
    REQUIRE_MESSAGE(launcher, err);
    REQUIRE(wait_for_child_stop(launcher->pid()));
    launcher->terminate();
    REQUIRE(::kill(launcher->pid(), SIGCONT) == 0);
    std::int64_t code = 0;
    REQUIRE(launcher->wait(&code));
    CHECK(code == 0);
}

TEST_CASE("runner: a page link or a stream link of this computer becomes the stream URL") {
    std::string err;
    const std::string token = "OHD2DeXPUL-50Xq5BD4cNKIvVnuNIRt-";
    CHECK(cr::stream_url_of("http://127.0.0.1:51988/?token=" + token, &err) ==
          "ws://127.0.0.1:51988/v3/stream?token=" + token);
    CHECK(cr::stream_url_of("ws://localhost:80/v3/stream?token=" + token, &err) ==
          "ws://localhost:80/v3/stream?token=" + token);
    CHECK(cr::stream_url_of("http://10.0.0.2:51988/?token=" + token, &err).empty());
    CHECK(cr::stream_url_of("http://127.0.0.1:51988/", &err).empty());
    CHECK(cr::stream_url_of("ftp://127.0.0.1:1/?token=" + token, &err).empty());
    CHECK(cr::stream_url_of("http://127.0.0.1:x/?token=" + token, &err).empty());
}

TEST_CASE("runner: demo environment overrides inherited caches and preserves the run contract") {
    Workspace w("runner_demo_environment");
    std::ofstream(w.ws + "/scripts/environment.py") <<
        "import json, os\n"
        "print(json.dumps({key: os.environ[key] for key in "
        "['HF_HOME', 'TORCH_HOME', 'CALIPER_RUN_ID', 'PYTHONUNBUFFERED']}), flush=True)\n";
    cr::ModelRunner::Options o;
    o.workspace = w.ws;
    o.python = w.python.empty() ? "python3" : w.python;
    o.environment = {{"HF_HOME", w.ws + "/models/huggingface"}, {"TORCH_HOME", w.ws + "/models/torch"},
                     {"CALIPER_RUN_ID", "ignored"}, {"PYTHONUNBUFFERED", "0"}};
    cr::ModelRunner runner(o);
    cb::RunStartRequest request;
    request.id = "environment";
    request.script = "scripts/environment.py";
    request.script_path = w.ws + "/" + request.script;
    cb::RunEntry entry;
    REQUIRE(!runner.start(request, &entry));
    REQUIRE(runner.wait_for(state_is(entry.id, "exited")));
    const auto output = json::parse(read_file(w.ws + "/runs/environment/output.log"));
    CHECK(output["HF_HOME"] == w.ws + "/models/huggingface");
    CHECK(output["TORCH_HOME"] == w.ws + "/models/torch");
    CHECK(output["CALIPER_RUN_ID"] == "environment");
    CHECK(output["PYTHONUNBUFFERED"] == "1");
}

TEST_CASE("runner: a start that writes no link fails at the start limit, and its process ends") {
    Workspace w("runner_no_link");
    std::ofstream(w.ws + "/scripts/silent.py")
        << "import signal\nprint('silent', flush=True)\nsignal.raise_signal(signal.SIGSTOP)\nsignal.pause()\n";
    // The runner's passes wait until the script has printed its line, so that
    // a slow start of the interpreter cannot meet the short start limit first.
    PassGate gate;
    gate.close_at = 1;
    cr::ModelRunner::Options o;
    o.workspace = w.ws;
    o.python = w.python.empty() ? "python3" : w.python;
    o.start_limit_s = 1.0;
    o.kill_grace_s = 1.0;
    o.before_pass = [&] { gate.before_pass(); };
    cr::ModelRunner runner(o);
    struct Opener {
        PassGate& g;
        ~Opener() { g.open(); }   // before the runner's shutdown, also when a check fails
    } opener{gate};
    cb::RunStartRequest r;
    r.script_path = w.ws + "/scripts/silent.py";
    r.script = "scripts/silent.py";
    cb::RunEntry e;
    REQUIRE(!runner.start(r, &e));
    CHECK(e.id == "silent-1");
    CHECK(e.state == "starting");
    CHECK(fs::is_directory(w.ws + "/runs/silent-1"));
    bool awaiting_attachment = false;
    CHECK(runner.frame(false, "", &awaiting_attachment).empty());
    CHECK(awaiting_attachment);
    // The held runner cannot drain stdout. Wait for the flush in the child,
    // then resume it so that it can receive the runner's termination signal.
    const auto pids = runner.running_pids();
    REQUIRE(pids.size() == 1);
    REQUIRE(wait_for_child_stop(pids.front()));
    REQUIRE(::kill(pids.front(), SIGCONT) == 0);
    gate.open();
    REQUIRE(runner.wait_for(state_is("silent-1", "failed")));
    CHECK(runner.frame(false, "", &awaiting_attachment).empty());
    CHECK_FALSE(awaiting_attachment);
    const cb::RunEntry got = runner.list().at(0);
    REQUIRE(got.error);
    CHECK(got.error->find("no stream link") != std::string::npos);
    REQUIRE(got.exit_code);
    CHECK(*got.exit_code < 0);
    CHECK(runner.running_pids().empty());
    // The id of an existing run folder is refused; another one is chosen.
    r.id = "silent-1";
    CHECK(runner.start(r, &e).code == cb::kRunExists);
    r.id = "";
    REQUIRE(!runner.start(r, &e));
    CHECK(e.id == "silent-2");
    runner.shutdown();
    CHECK(runner.running_pids().empty());
    std::vector<std::string> lines;
    REQUIRE(!runner.logs("silent-1", 10, &lines));
    REQUIRE(!lines.empty());
    CHECK(lines.front() == "silent");
}

TEST_CASE("runner: a managed run starts, forks from a checkpoint with a lower lr, and both stop") {
    Workspace w("runner_fork");
    if (w.python.empty()) {
        MESSAGE("skipped: the build names no Python that imports Caliper LIB");
        return;
    }
    cr::ModelRunner::Options o;
    o.workspace = w.ws;
    o.python = w.python;
    cr::ModelRunner runner(o);
    Events events;
    runner.set_event_sink(&events);
    struct Guard {   // every child ends, also when a check fails
        cr::ModelRunner& r;
        ~Guard() { r.shutdown(); }
    } guard{runner};

    cb::RunEntry base;
    REQUIRE(!runner.start(w.start({"100000", "0.01"}, json{{"lr", 0.05}}, "base"), &base));
    CHECK(base.state == "starting");
    REQUIRE(runner.wait_for(state_is("base", "running")));
    // The app attaches to the new run at its next frame.
    std::string link = runner.frame(false, "");
    CHECK(link.rfind("http://127.0.0.1:", 0) == 0);
    CHECK(runner.frame(true, link).empty());
    CHECK(runner.list().at(0).attached);

    // Its loss is a run source, and it grows.
    // The checkpoint comparison needs the parent's first loss.
    REQUIRE(runner.wait_for([&](const auto&) { return !values_of(runner, "run:base/loss").empty(); }));
    cb::CatalogFilter filter;
    filter.kind = cb::CatalogKind::run;
    const cb::CatalogListResult listed = runner.catalog_provider()->list(filter);
    REQUIRE(listed.entries.size() == 1);
    CHECK(listed.entries[0].id == "run:base/loss");
    CHECK(runner.data_source()->generation("run:base/loss") > 0);

    // The run commands act on it through the runner's connection. The lookup
    // keeps the run that the app shows, and show_run() switches the app to it.
    runner.frame(true, "http://127.0.0.1:1/?token=another-scripts-token-xx");
    cb::Error err;
    cb::RunControl* control = runner.control_of("base", &err);
    REQUIRE(control);
    const cb::RunState st = control->state();
    CHECK(st.attached);
    CHECK(st.control);
    CHECK(st.script == "scripts/stand_in_run.py");
    bool has_checkpoint = false;
    for (const auto& a : st.actions) has_checkpoint = has_checkpoint || a.name == "caliper.checkpoint";
    CHECK(has_checkpoint);
    CHECK(runner.frame(true, "http://127.0.0.1:1/?token=another-scripts-token-xx").empty());
    CHECK(!runner.show_run("base"));
    CHECK(runner.frame(true, "http://127.0.0.1:1/?token=another-scripts-token-xx") == link);
    CHECK(runner.control_of("nope", &err) == nullptr);
    CHECK(err.code == cb::kRunNotFound);

    // A fork with a lower learning rate starts from the parent's checkpoint.
    cb::RunForkRequest fr;
    fr.parent = "base";
    fr.params = json{{"lr", 0.01}};
    cb::RunEntry fork;
    REQUIRE(!runner.fork(fr, &fork));
    CHECK(fork.id == "stand-in-run-1");
    CHECK(fork.parent == std::optional<std::string>("base"));
    REQUIRE(runner.wait_for(state_is(fork.id, "running")));
    REQUIRE(runner.wait_for([&](const auto&) {
        for (float v : values_of(runner, "run:" + fork.id + "/loss"))
            if (!std::isnan(v)) return true;
        return false;
    }));
    // The fork resumed at the checkpoint's step: its first loss continues the
    // parent's at the lower rate, below the parent's first loss.
    const std::vector<std::string> checkpoints = [&] {
        std::vector<std::string> out;
        for (const auto& f : fs::directory_iterator(w.ws + "/runs/base"))
            if (f.path().filename().u8string().rfind("checkpoint-", 0) == 0) out.push_back(f.path().u8string());
        return out;
    }();
    REQUIRE(checkpoints.size() == 1);
    const json ck = json::parse(read_file(checkpoints[0]));
    const std::vector<float> forked = values_of(runner, "run:" + fork.id + "/loss");
    const std::vector<float> parent = values_of(runner, "run:base/loss");
    // The fork's source starts at the checkpoint's step, after NaN values,
    // so that its curve continues its parent's on one step axis.
    const std::size_t at = static_cast<std::size_t>(ck["step"].get<std::uint64_t>());
    REQUIRE(forked.size() > at);
    for (std::size_t i = 0; i < at; ++i) CHECK(std::isnan(forked[i]));
    // caliper.series transmits loss values as IEEE 754 float32 (RunConnection::Series::values).
    CHECK(forked[at] == static_cast<float>(ck["loss"].get<double>() * (1.0 - 0.01)));
    CHECK(forked[at] < parent.front());
    std::vector<std::string> lines;
    REQUIRE(!runner.logs(fork.id, 200, &lines));
    bool resumed = false;
    for (const auto& l : lines) resumed = resumed || l.find("resumed from checkpoint-") == 0;
    CHECK(resumed);

    // Both stop at their next checkpoint and exit with code 0.
    cb::RunEntry stopped;
    REQUIRE(!runner.stop("base", 30, &stopped));
    CHECK(stopped.stopping);
    REQUIRE(!runner.stop(fork.id, 30, &stopped));
    REQUIRE(runner.wait_for(state_is("base", "exited")));
    REQUIRE(runner.wait_for(state_is(fork.id, "exited")));
    for (const auto& e : runner.list()) {
        REQUIRE(e.exit_code);
        CHECK(*e.exit_code == 0);
    }
    CHECK(runner.running_pids().empty());
    REQUIRE(!runner.logs("base", 3, &lines));
    REQUIRE(lines.size() >= 1);
    CHECK(lines.back().find("stopped at step") == 0);
    // The series stay after the runs end, with every value the run had sent.
    CHECK(values_of(runner, "run:base/loss").size() >= parent.size());
    // A finished run has no control.
    CHECK(runner.control_of("base", &err) == nullptr);
    CHECK(err.code == cb::kRunNotReady);
    // A state change wakes waiters before the loop delivers its events.
    // Both children exited. Join the loop before reading the final event.
    runner.shutdown();
    const std::vector<std::string> seen = events.states("base");
    CHECK(seen == std::vector<std::string>{"starting", "running", "exited"});
    runner.set_event_sink(nullptr);
}

// The link file of a run: in the app data, with a name from the app process, the workspace and the run.
fs::path link_file_of(const std::string& workspace, const std::string& id) {
    return fs::path(caliper::app_data_path("run-links")) /
           (std::to_string(cr::current_process_id()) + "-" + cb::command_sha256_hex(workspace).substr(0, 16) + "-" + id + ".txt");
}

std::string token_of(const std::string& link) {
    const std::string key = CALIPER_NET_TOKEN_PARAM "=";
    const std::size_t at = link.find(key);
    return at == std::string::npos ? std::string() : link.substr(at + key.size());
}

namespace {

// The lines of a script that write the link of its `server`, as caliper.watch() does.
const std::string kWritesLink = std::string("link = os.environ['") + caliper_env::kRunLinkFile + "']\n"
    "with open(link + '.tmp', 'w', opener=lambda path, flags: os.open(path, flags, 0o600)) as f:\n"
    "    f.write(server._control_url)\n"
    "os.replace(link + '.tmp', link)\n";

}  // namespace

// Agents read the output of a run with run.logs, and other tools read the workspace. Thus the link that controls
// the run is only in a private file of the app data, and only while the run lives.
TEST_CASE("runner: the control link of a run is in no log and in no file of the workspace, and it ends with the run") {
    Workspace w("runner_private_link");
    if (w.python.empty()) {
        MESSAGE("skipped: the build names no Python that imports Caliper Py");
        return;
    }
    // The script prints the public link of its server, and it ends when it reads a line from the pipe quit in its folder.
    std::ofstream(w.ws + "/scripts/prints_link.py")
        << "import os\nimport caliper\nserver = caliper.serve()\nprint('watch', server.url, flush=True)\n"
           "quit = os.path.join(os.environ['" << caliper_env::kRunDir << "'], 'quit')\nos.mkfifo(quit)\n"
           << kWritesLink << "open(quit).readline()\n";
    cr::ModelRunner::Options o;
    o.workspace = w.ws;
    o.python = w.python;
    cr::ModelRunner runner(o);
    auto opened = cb::Session::open(caliper_test::format_checks, w.ws);
    REQUIRE(opened.session);
    struct Guard {   // the session lets go of the runner before it ends
        cr::ModelRunner& runner;
        cb::Session& session;
        ~Guard() {
            session.set_model_runner(nullptr);
            runner.shutdown();
        }
    } guard{runner, *opened.session};
    opened.session->set_model_runner(&runner);

    // A file from an earlier run of this name: the runner must not connect to its link.
    const fs::path link_file = link_file_of(w.ws, "private-link");
    fs::create_directories(link_file.parent_path());
    std::ofstream(link_file) << "http://127.0.0.1:1/?token=abcdefghijklmnopqrstuvwxyz";
    cb::RunStartRequest request;
    request.script_path = w.ws + "/scripts/prints_link.py";
    request.script = "scripts/prints_link.py";
    request.id = "private-link";
    cb::RunEntry entry;
    REQUIRE(!runner.start(request, &entry));
    REQUIRE(reaches(runner, entry.id, "running"));
    const std::string link = read_file(link_file.string());
    const std::string control = token_of(link);
    REQUIRE_FALSE(control.empty());
    CHECK((fs::status(link_file).permissions() & fs::perms::mask) == (fs::perms::owner_read | fs::perms::owner_write));
    CHECK((fs::status(link_file.parent_path()).permissions() & fs::perms::mask) == fs::perms::owner_all);
    const auto logged = [&] {
        cb::CommandInvocation logs;
        logs.name = "run.logs";
        logs.args = {{"run", entry.id}, {"lines", 200}};
        logs.origin = cb::CommandOrigin::mcp;
        const auto reply = opened.session->invoke(logs);
        REQUIRE_MESSAGE(reply.ok, reply.error.message);
        return reply.result().at("lines").get<std::vector<std::string>>();
    };
    std::string watch;
    for (const std::string& line : logged())
        if (line.rfind("watch ", 0) == 0) watch = line.substr(6);
    REQUIRE_FALSE(token_of(watch).empty());
    CHECK(token_of(watch) != control);

    // Both links name the run. With the link that watches, a command that controls the run makes the app attach
    // the other one.
    CHECK(runner.run_for_stream(link) == entry.id);
    CHECK(runner.run_for_stream(watch) == entry.id);
    CHECK(runner.run_for_stream("http://127.0.0.1:1/?token=" + control).empty());
    (void)runner.frame(true, watch);
    CHECK(runner.list().at(0).attached);
    cb::Error error;
    CHECK(runner.control_of(cb::kUserRunId, &error) == nullptr);
    CHECK(error.code == cb::kRunNotFound);
    CHECK(runner.control_of(entry.id, &error) != nullptr);
    CHECK(runner.frame(true, watch).empty());
    CHECK(!runner.show_run(entry.id));
    CHECK(runner.frame(true, watch) == link);

    std::ofstream(w.ws + "/runs/private-link/quit") << "now\n";
    REQUIRE(reaches(runner, entry.id, "exited"));
    CHECK_FALSE(fs::exists(link_file));
    CHECK(runner.run_for_stream(watch).empty());   // another process can take the port now
    for (const std::string& line : logged()) CHECK(line.find(control) == std::string::npos);
    for (const auto& file : fs::recursive_directory_iterator(w.ws))
        if (file.is_regular_file()) CHECK_MESSAGE(read_file(file.path().string()).find(control) == std::string::npos, file.path().string());
}

// The name of a link file and of an agent's API file holds the process ID of the app, which owns the file.
TEST_CASE("runner: the start of a runner removes the files of an ended app and keeps the files of an app that runs") {
    cr::ChildSpec spec;
    spec.program = "/bin/sh";
    spec.args = {"-c", "read line"};
    int input[2];
    REQUIRE(::pipe(input) == 0);
    REQUIRE(::fcntl(input[1], F_SETFD, FD_CLOEXEC) == 0);
    spec.input_fd = input[0];
    std::string error;
    auto running = cr::start_child(spec, &error);   // it waits for its input
    REQUIRE_MESSAGE(running, error);
    spec.args = {"-c", "exit 0"};
    spec.input_fd = -1;
    auto ended = cr::start_child(spec, &error);
    REQUIRE_MESSAGE(ended, error);
    std::int64_t code = 0;
    REQUIRE(ended->wait(&code));
    CHECK(cr::process_runs(cr::current_process_id()));
    CHECK(cr::process_runs(running->pid()));
    CHECK_FALSE(cr::process_runs(ended->pid()));
    CHECK_FALSE(cr::process_runs(0));

    const fs::path root = caliper::app_data_dir();
    fs::create_directories(root / "run-links");
    const auto files_of = [&](std::int64_t pid) {
        const std::string id = std::to_string(pid);
        return std::vector<fs::path>{root / "run-links" / (id + "-0123456789abcdef-train-1.txt"),
                                     root / ("api-agent-" + id + "-1.json")};
    };
    std::vector<fs::path> kept = files_of(running->pid());
    for (const fs::path& file : files_of(cr::current_process_id())) kept.push_back(file);
    kept.push_back(root / "run-links" / (std::to_string(ended->pid()) + ".txt"));   // not a name of the runner
    kept.push_back(root / "run-links" / "notes.txt");
    for (const auto& files : {kept, files_of(ended->pid())})
        for (const fs::path& file : files) std::ofstream(file) << "text";
    {
        cr::ModelRunner::Options o;
        o.workspace = fresh_dir("runner_ended_app");
        cr::ModelRunner runner(o);
    }
    for (const fs::path& file : files_of(ended->pid())) CHECK_MESSAGE(!fs::exists(file), file.string());
    for (const fs::path& file : kept) {
        CHECK_MESSAGE(fs::exists(file), file.string());
        fs::remove(file);
    }
    ::close(input[1]);
    ::close(input[0]);
    CHECK(running->wait(&code));
}

// Another process can listen on the port of a run after the server of the run closes. Its stream is not the stream of
// the run, and the link that controls the run goes to no other server.
TEST_CASE("runner: a stream of another process on the port of a run is not the stream of that run") {
    Workspace w("runner_same_port");
    if (w.python.empty()) {
        MESSAGE("skipped: the build names no Python that imports Caliper Py");
        return;
    }
    // The script reads the pipe orders in its folder. It closes its server at the first line and crashes at the second.
    std::ofstream(w.ws + "/scripts/closes.py")
        << "import os, signal\nimport caliper\nserver = caliper.serve()\n"
           "path = os.path.join(os.environ['" << caliper_env::kRunDir << "'], 'orders')\nos.mkfifo(path)\n"
           << kWritesLink <<
           "with open(path) as orders:\n"
           "    orders.readline()\n    server.close()\n    orders.readline()\n"
           "os.kill(os.getpid(), signal.SIGKILL)\n";
    struct App final : cb::RunControl {
        cb::RunState state() override { return {}; }
        cb::Error set_param(const std::string&, const json&) override { return {}; }
        cb::Error run_action(const std::string&) override { return {}; }
        cb::Error pause(cb::RunPauseOp, std::int64_t) override { return {}; }
    } app;
    cr::ModelRunner::Options o;
    o.workspace = w.ws;
    o.python = w.python;
    cr::ModelRunner runner(o);
    runner.set_app_control(&app);
    cb::RunStartRequest request;
    request.script_path = w.ws + "/scripts/closes.py";
    request.script = "scripts/closes.py";
    cb::RunEntry entry;
    REQUIRE(!runner.start(request, &entry));
    REQUIRE(reaches(runner, entry.id, "running"));
    std::ofstream orders(w.ws + "/runs/" + entry.id + "/orders");
    const fs::path link_file = link_file_of(w.ws, entry.id);
    const std::string link = read_file(link_file.string());
    CHECK(runner.frame(false, "") == link);   // the app attaches a new run
    const auto process_runs = runner.process_check(entry.id);
    CHECK(process_runs());

    // The server of the run holds its port on 127.0.0.1. The same port number on another address is another server.
    const std::string token = "another-process-owns-this";
    const std::string port = std::to_string(cr::stream_port_of(link));
    const std::string other = "http://127.0.0.1:" + port + "/?token=" + token;
    CHECK(runner.run_for_stream(other) == entry.id);
    CHECK(runner.run_for_stream("http://localhost:" + port + "/?token=" + token) == entry.id);
    CHECK(runner.run_for_stream("http://10.0.0.2:" + port + "/?token=" + token).empty());
    CHECK(runner.run_for_stream("http://127.0.0.2:" + port + "/?token=" + token).empty());

    const auto is_another_stream = [&] {
        CHECK(runner.run_for_stream(other).empty());
        CHECK(runner.frame(true, other).empty());
        CHECK_FALSE(runner.list().at(0).attached);
        cb::Error error;
        CHECK(runner.control_of(cb::kUserRunId, &error) == &app);
        CHECK(runner.control_of(entry.id, &error) == nullptr);
        CHECK(error.code == cb::kRunNotReady);
        CHECK(runner.show_run(entry.id).code == cb::kRunNotReady);
        CHECK(runner.frame(true, other).empty());   // the app gets no link to attach
    };
    // The process still runs after its server closed, and another server takes the port.
    orders << "close" << std::endl;
    REQUIRE(runner.wait_for([&](const auto&) { return runner.run_for_stream(other).empty(); }));
    CHECK(process_runs());
    caliper_net::Server server;
    std::string why;
    REQUIRE_MESSAGE(server.listen(static_cast<std::uint16_t>(std::stoi(port)), &why), why);
    is_another_stream();

    // A crash ends the run, its link file and the permission of the app to connect with its link.
    orders << "crash" << std::endl;
    REQUIRE(reaches(runner, entry.id, "failed"));
    CHECK_FALSE(process_runs());
    CHECK_FALSE(fs::exists(link_file));
    is_another_stream();
}

TEST_CASE("runner: run.list adds the person's own attached script as user") {
    const std::string ws = fresh_dir("runner_user");
    cr::ModelRunner::Options o;
    o.workspace = ws;
    cr::ModelRunner runner(o);
    struct App final : cb::RunControl {
        cb::RunState state() override {
            cb::RunState s;
            s.attached = true;
            s.script = "mine.py";
            s.state = "paused";
            s.step = 9;
            return s;
        }
        cb::Error set_param(const std::string&, const json&) override { return {}; }
        cb::Error run_action(const std::string&) override { return {}; }
        cb::Error pause(cb::RunPauseOp, std::int64_t) override { return {}; }
    } app;
    runner.set_app_control(&app);
    CHECK(runner.list().empty());
    runner.frame(true, "http://127.0.0.1:2/?token=the-persons-own-script-token");
    const auto runs = runner.list();
    REQUIRE(runs.size() == 1);
    CHECK(runs[0].id == "user");
    CHECK_FALSE(runs[0].managed);
    CHECK(runs[0].state == "paused");
    CHECK(runs[0].script == "mine.py");
    CHECK(runs[0].step == std::optional<std::uint64_t>(9));
    cb::Error err;
    CHECK(runner.control_of("user", &err) == &app);
    runner.frame(false, "");
    CHECK(runner.control_of("user", &err) == nullptr);
    runner.set_app_control(nullptr);
}

namespace {

// A runner of the stand-in that every check ends, also when one fails.
struct StandIn {
    Workspace w;
    cr::ModelRunner runner;
    explicit StandIn(const std::string& name, std::function<void()> before_pass = {})
        : w(name), runner([&] {
              cr::ModelRunner::Options o;
              o.workspace = w.ws;
              o.python = w.python;
              o.before_pass = std::move(before_pass);
              return o;
          }()) {}
    ~StandIn() { runner.shutdown(); }
};

}  // namespace

// Two live runs, and the app shows the second one. A read of the first run changes nothing. A command that changes the
// first run also shows it.
TEST_CASE("runner: run.state of another run keeps the run that the app shows, and run.pause shows its run") {
    StandIn t("runner_state_read");
    REQUIRE(!t.w.python.empty());
    auto opened = cb::Session::open(caliper_test::format_checks, t.w.ws);
    REQUIRE(opened.session);
    struct Guard {   // the session lets go of the runner before it ends
        cb::Session& session;
        ~Guard() { session.set_model_runner(nullptr); }
    } guard{*opened.session};
    opened.session->set_model_runner(&t.runner);
    for (const char* id : {"first", "second"}) {
        cb::RunEntry run;
        REQUIRE(!t.runner.start(t.w.start({"1000000000", "0.01"}, json::object(), id), &run));
        REQUIRE(reaches(t.runner, id, "running"));
    }
    const std::string first = read_file(link_file_of(t.w.ws, "first").string());
    const std::string second = read_file(link_file_of(t.w.ws, "second").string());
    CHECK(t.runner.frame(false, "") == second);   // the app attaches the newest run
    const auto shown = [&] {
        std::vector<std::string> ids;
        for (const cb::RunEntry& run : t.runner.list())
            if (run.attached) ids.push_back(run.id);
        return ids;
    };
    const auto invoke = [&](const std::string& name, json args) {
        cb::CommandInvocation command;
        command.name = name;
        command.args = std::move(args);
        command.origin = cb::CommandOrigin::ui;
        const auto reply = opened.session->invoke(command);
        REQUIRE_MESSAGE(reply.ok, reply.error.message);
        return reply.result();
    };

    // Each read comes before the next frame, thus a switch that the read asks for shows in that frame.
    REQUIRE(t.runner.wait_for([&](const auto&) { return invoke("run.state", {{"run", "first"}}).at("control").template get<bool>(); }));
    CHECK(t.runner.frame(true, second).empty());
    CHECK(shown() == std::vector<std::string>{"second"});

    invoke("run.pause", {{"run", "first"}, {"op", "pause"}});
    CHECK(t.runner.frame(true, second) == first);
    CHECK(t.runner.frame(true, first).empty());
    CHECK(shown() == std::vector<std::string>{"first"});
}

TEST_CASE("runner: app shutdown preserves an exit that the kernel already reported") {
    Workspace w("runner_exit_before_quit");
    std::ofstream(w.ws + "/scripts/stand_in_run.py") << "raise SystemExit(7)\n";
    Events sink;
    PassGate gate;
    gate.close_at = 1;
    cr::ModelRunner::Options options;
    options.workspace = w.ws;
    options.python = w.python.empty() ? "python3" : w.python;
    options.before_pass = [&] { gate.before_pass(); };
    cr::ModelRunner runner(options);
    runner.set_event_sink(&sink);
    struct Release {
        PassGate& gate;
        ~Release() { gate.open(); }
    } release{gate};
    cb::RunEntry run;
    REQUIRE(!runner.start(w.start({}, json::object(), "base"), &run));
    const auto pids = runner.running_pids();
    REQUIRE(pids.size() == 1);
    siginfo_t status{};
    REQUIRE(::waitid(P_PID, pids.front(), &status, WEXITED | WNOWAIT) == 0);
    REQUIRE(status.si_status == 7);
    runner.begin_shutdown();
    gate.open();
    runner.shutdown();
    REQUIRE_FALSE(sink.events.empty());
    CHECK(sink.events.back().fields.at("end") == "error");
    CHECK(sink.events.back().fields.at("exit_code") == 7);
}

TEST_CASE("runner: app shutdown sends the stop action and publishes the process exit" *
          doctest::skip(std::string(CALIPER_RUNNER_TEST_PYTHON).empty())) {
    struct Sink final : cb::EventSink {
        std::promise<bool> ready;
        std::promise<cb::Event> end;
        bool announced = false;
        std::uint64_t seq = 0;
        std::uint64_t push(cb::Event event) override {
            const auto& state = event.fields.at("state");
            const bool terminal = state == "exited" || state == "failed";
            if (!announced && (state == "running" || terminal)) {
                announced = true;
                ready.set_value(!terminal);
            }
            if (terminal) end.set_value(std::move(event));
            return ++seq;
        }
    } sink;
    StandIn t("runner_app_shutdown");
    t.runner.set_event_sink(&sink);
    cb::RunEntry run;
    REQUIRE(!t.runner.start(t.w.start({"100000", "0"}, json::object(), "base"), &run));
    REQUIRE(sink.ready.get_future().get());
    t.runner.begin_shutdown();
    const auto event = sink.end.get_future().get();
    CHECK(event.fields.at("end") == "shutdown");
    CHECK(event.fields.at("exit_code") == 0);
    t.runner.shutdown();
    CHECK_FALSE(t.runner.shutdown_pending());
    CHECK(t.runner.running_pids().empty());
    std::vector<std::string> lines;
    REQUIRE(!t.runner.logs("base", 1, &lines));
    REQUIRE_FALSE(lines.empty());
    CHECK(lines.back().find("stopped at step") != std::string::npos);
}

TEST_CASE("runner: a stop ends a fork that waits for its checkpoint, and the checkpoint starts nothing") {
    if (std::string(CALIPER_RUNNER_TEST_PYTHON).empty()) {
        MESSAGE("skipped: the build names no Python that imports Caliper LIB");
        return;
    }
    PassGate gate;
    StandIn t("runner_stop_waiting_fork", [&] { gate.before_pass(); });
    struct Release {
        PassGate& gate;
        ~Release() { gate.open(); }
    } release{gate};
    cr::ModelRunner& runner = t.runner;
    cb::RunEntry base;
    REQUIRE(!runner.start(t.w.start({"100000", "0"}, json::object(), "base"), &base));
    REQUIRE(runner.wait_for(state_is("base", "running")));
    // Stop the fork before the runner can send its request to the parent.
    gate.hold_next();
    cb::RunForkRequest fr;
    fr.parent = "base";
    cb::RunEntry fork;
    REQUIRE(!runner.fork(fr, &fork));
    CHECK(fork.state == "starting");
    cb::RunEntry stopped;
    REQUIRE(!runner.stop(fork.id, 10, &stopped));
    CHECK(stopped.state == "exited");
    CHECK(stopped.stopping);
    gate.open();
    // The parent publishes a complete JSON file by rename before it replies.
    const std::string checkpoint_dir = t.w.ws + "/runs/base";
    REQUIRE(runner.wait_for([&](const auto&) {
        for (const auto& f : fs::directory_iterator(checkpoint_dir))
            if (f.path().extension() == ".json" && f.path().filename().u8string().rfind("checkpoint-", 0) == 0)
                return true;
        return false;
    }));
    CHECK(runner.running_pids().size() == 1);
    REQUIRE(!runner.stop("base", 30, &stopped));
    REQUIRE(runner.wait_for(state_is("base", "exited")));
    // The parent's end read every reply that it sent, so the checkpoint's
    // reply has been handled here, also on a slow machine: it started nothing.
    const std::vector<cb::RunEntry> runs = runner.list();
    const cb::RunEntry* after = find(runs, fork.id);
    REQUIRE(after);
    CHECK(after->state == "exited");
    CHECK_FALSE(fs::exists(t.w.ws + "/runs/" + fork.id + "/output.log"));
    CHECK(runner.running_pids().empty());
}

TEST_CASE("runner: a script that ends with another code than 0 during a stop failed, and one that the runner ends stopped") {
    if (std::string(CALIPER_RUNNER_TEST_PYTHON).empty()) {
        MESSAGE("skipped: the build names no Python that imports Caliper LIB");
        return;
    }
    StandIn t("runner_stop_outcomes");
    // The script publishes the link after it creates its pipe. Only the first child gets a quit message.
    std::ofstream(t.w.ws + "/scripts/quits.py")
        << "import os, sys\nimport caliper\nserver = caliper.serve()\n"
           "run_dir = os.environ['" << caliper_env::kRunDir << "']\n"
           "quit_file = os.path.join(run_dir, 'quit')\nos.mkfifo(quit_file)\n"
           "with open(os.path.join(run_dir, 'link.tmp'), 'w') as f:\n    f.write(server._control_url)\n"
           "os.replace(os.path.join(run_dir, 'link.tmp'), os.environ['" << caliper_env::kRunLinkFile << "'])\n"
           "with open(quit_file) as f:\n    f.readline()\n"
           "sys.exit(3)\n";
    cr::ModelRunner& runner = t.runner;
    for (const std::string id : {"quits", "ignores"}) {
        cb::RunStartRequest r;
        r.script_path = t.w.ws + "/scripts/quits.py";
        r.script = "scripts/quits.py";
        r.id = id;
        cb::RunEntry e;
        REQUIRE(!runner.start(r, &e));
    }
    REQUIRE(runner.wait_for(state_is("quits", "running")));
    REQUIRE(runner.wait_for(state_is("ignores", "running")));
    // The stop waits for a checkpoint that never comes, and the script ends on its own with 3.
    cb::RunEntry stopped;
    REQUIRE(!runner.stop("quits", 60, &stopped));
    CHECK(stopped.stopping);
    std::ofstream(t.w.ws + "/runs/quits/quit") << "now\n";
    REQUIRE(runner.wait_for(state_is("quits", "failed")));
    // The runner ends a script that reaches no checkpoint after the limit: a stop, not a failure.
    REQUIRE(!runner.stop("ignores", 1, &stopped));
    REQUIRE(runner.wait_for(state_is("ignores", "exited")));
    const std::vector<cb::RunEntry> runs = runner.list();
    const cb::RunEntry* quits = find(runs, "quits");
    const cb::RunEntry* ignores = find(runs, "ignores");
    REQUIRE(quits);
    REQUIRE(ignores);
    REQUIRE(quits->exit_code);
    CHECK(*quits->exit_code == 3);
    REQUIRE(quits->error);
    CHECK(quits->error->find("exit code 3") != std::string::npos);
    REQUIRE(ignores->exit_code);
    // The Python handler exits through cleanup on SIGTERM. A process
    // that cannot run the handler can also end directly from the signal.
    CHECK((*ignores->exit_code == 128 + SIGTERM || *ignores->exit_code < 0));
    CHECK_FALSE(ignores->error);
    CHECK(runner.running_pids().empty());
}

TEST_CASE("runner: a script that fails before it opens its stream leaves the last line of its output for the app only") {
    if (std::string(CALIPER_RUNNER_TEST_PYTHON).empty()) {
        MESSAGE("skipped: the build names no Python that imports Caliper Py");
        return;
    }
    Events events;
    StandIn t("runner_failure_text");
    // An uncaught exit with a text writes it as the last line and gives the code 1. A silent exit writes nothing.
    std::ofstream(t.w.ws + "/scripts/speaks.py")
        << "import sys\nprint('reading the data', flush=True)\nsys.exit('The data folder is a file\\n  ')\n";
    std::ofstream(t.w.ws + "/scripts/silent.py") << "import sys\nsys.exit(4)\n";
    cr::ModelRunner& runner = t.runner;
    runner.set_event_sink(&events);
    for (const std::string id : {"speaks", "silent"}) {
        cb::RunStartRequest r;
        r.script = "scripts/" + id + ".py";
        r.script_path = t.w.ws + "/" + r.script;
        r.id = id;
        cb::RunEntry e;
        REQUIRE(!runner.start(r, &e));
        REQUIRE(runner.wait_for(state_is(id, "failed"), 60000));
    }
    const std::vector<cb::RunEntry> runs = runner.list();
    const cb::RunEntry* speaks = find(runs, "speaks");
    const cb::RunEntry* silent = find(runs, "silent");
    REQUIRE(speaks);
    REQUIRE(silent);
    CHECK(cb::run_failure(*speaks).app == "The data folder is a file. The output is in runs/speaks/output.log.");
    CHECK(cb::run_failure(*speaks).shared ==
          "The script ended with exit code 1. The output is in runs/speaks/output.log.");
    CHECK(cb::run_entry_json(*speaks).dump().find("data folder") == std::string::npos);
    CHECK(cb::run_failure(*silent).app == "The script ended with exit code 4. The output is in runs/silent/output.log.");
    CHECK(cb::run_failure(*silent).app == cb::run_failure(*silent).shared);
    runner.shutdown();   // no event follows
    REQUIRE_FALSE(events.states("speaks").empty());
    CHECK(events.states("speaks").back() == "failed");
    for (const cb::Event& event : events.events) CHECK(event.fields.dump().find("data folder") == std::string::npos);
}

TEST_CASE("runner: a run that a signal ends names the signal and says that the script did not end by itself") {
    if (std::string(CALIPER_RUNNER_TEST_PYTHON).empty()) {
        MESSAGE("skipped: the build names no Python that imports Caliper Py");
        return;
    }
    StandIn t("runner_signal_end");
    std::ofstream(t.w.ws + "/scripts/killed.py")
        << "import os, signal\nprint('step 12', flush=True)\nos.kill(os.getpid(), signal.SIGKILL)\n";
    cb::RunStartRequest r;
    r.script_path = t.w.ws + "/scripts/killed.py";
    r.script = "scripts/killed.py";
    r.id = "killed";
    cb::RunEntry e;
    REQUIRE(!t.runner.start(r, &e));
    REQUIRE(t.runner.wait_for(state_is("killed", "failed")));
    const std::vector<cb::RunEntry> runs = t.runner.list();
    const cb::RunEntry* killed = find(runs, "killed");
    REQUIRE(killed);
    REQUIRE(killed->exit_code);
    CHECK(*killed->exit_code == -SIGKILL);
    REQUIRE(killed->error);
    CHECK(*killed->error == "The script did not end by itself but by signal " + std::to_string(SIGKILL) +
                                "; run.logs shows its output.");
    CHECK(killed->last_line.empty());
    CHECK(cb::run_failure(*killed).app == "The script did not end by itself but by signal " + std::to_string(SIGKILL) +
                                             ". The output is in runs/killed/output.log.");
    CHECK(cb::run_failure(*killed).app == cb::run_failure(*killed).shared);
}

TEST_CASE("runner: a fork starts when its parent exits in the pass of its checkpoint reply") {
    if (std::string(CALIPER_RUNNER_TEST_PYTHON).empty()) {
        MESSAGE("skipped: the build names no Python that imports Caliper LIB");
        return;
    }
    PassGate gate;
    StandIn t("runner_fork_parent_exits", [&] { gate.before_pass(); });
    struct Opener {
        PassGate& g;
        ~Opener() { g.open(); }   // before the runner's shutdown, also when a check fails
    } opener{gate};
    cr::ModelRunner& runner = t.runner;
    cb::RunEntry base;
    REQUIRE(!runner.start(t.w.start({"100000", "0.02", "exit-after-checkpoint"}, json::object(), "base"), &base));
    REQUIRE(runner.wait_for(state_is("base", "running")));
    cb::RunForkRequest fr;
    fr.parent = "base";
    fr.params = json{{"lr", 0.01}};
    cb::RunEntry fork;
    // The order that a slow machine gives: one pass writes the checkpoint
    // request, then the runner reads nothing until the parent has replied,
    // closed its stream and ended. The runner is held before the fork, so
    // that no pass can run between the request and the hold. The parent is
    // stopped until the runner is held again, because a running parent can
    // reply and say BYE before that one pass reads. The pass then starts the
    // fork and closes the connection, and no socket is left for the reset.
    gate.hold_next();
    const auto pids = runner.running_pids();
    REQUIRE(pids.size() == 1);
    REQUIRE(::kill(pids.front(), SIGSTOP) == 0);
    REQUIRE(wait_for_child_stop(pids.front()));
    REQUIRE(!runner.fork(fr, &fork));
    gate.hold_next();
    REQUIRE(::kill(pids.front(), SIGCONT) == 0);
    // Leave the exit status for the runner when it resumes.
    siginfo_t ended{};
    REQUIRE(::waitid(P_PID, pids.front(), &ended, WEXITED | WNOWAIT) == 0);
    REQUIRE(ended.si_code == CLD_EXITED);
    {
        const std::vector<cb::RunEntry> held = runner.list();
        const cb::RunEntry* f = find(held, fork.id);
        REQUIRE(f);
        CHECK(f->state == "starting");   // the runner has not read the reply yet
    }
    // Then the runner's first poll writes before it reads, into a socket
    // that the ended parent has reset: a frame waits in the runner's queue
    // (a pause for the parent), and the reset is there already. A ping
    // written beside the runner's connection reaches the parent's closed
    // socket, whose system answers with the reset; a later write fails once
    // the runner's socket took it. The reply is still unread, so the runner
    // starts the fork only if it reads what is left after its write failed
    // (src/protocol/net/ws_connection.cpp).
    {
        const std::string link = read_file(link_file_of(t.w.ws, "base").string());
        const std::size_t colon = link.find("127.0.0.1:");
        REQUIRE(colon != std::string::npos);
        const int port = std::atoi(link.c_str() + colon + 10);
        REQUIRE(port > 0);
        int sock = -1;
        const long limit = ::sysconf(_SC_OPEN_MAX);
        for (int fd = 0; fd < limit && sock < 0; ++fd) {
            sockaddr_in theirs{};
            socklen_t tl = sizeof theirs;
            if (::getpeername(fd, (sockaddr*)&theirs, &tl) == 0 && theirs.sin_family == AF_INET &&
                ntohs(theirs.sin_port) == port)
                sock = fd;
        }
        REQUIRE(sock >= 0);
#ifdef MSG_NOSIGNAL
        const int flags = MSG_NOSIGNAL;
#else
        const int flags = 0;   // Apple: the runner's socket has SO_NOSIGPIPE
#endif
        const unsigned char ping[] = {0x89, 0x80, 0, 0, 0, 0};   // a masked ping with no payload
        if (::send(sock, ping, sizeof ping, flags) < 0) {
            REQUIRE((errno == EPIPE || errno == ECONNRESET));
        } else {
            REQUIRE(caliper_test::wait_for_reset(sock));
        }
        cb::Error ce;
        cb::RunControl* control = runner.control_of("base", &ce);
        REQUIRE(control);
        REQUIRE(!control->pause(cb::RunPauseOp::pause, 1));
    }
    gate.open();
    REQUIRE(runner.wait_for([&](const std::vector<cb::RunEntry>& runs) {
        const cb::RunEntry* f = find(runs, fork.id);
        return f && f->state != "starting";
    }));
    REQUIRE(runner.wait_for(state_is("base", "exited")));
    const std::vector<cb::RunEntry> runs = runner.list();
    const cb::RunEntry* f = find(runs, fork.id);
    REQUIRE(f);
    INFO("the fork: " << f->state << " " << f->error.value_or(""));
    CHECK(f->state == "running");
    std::vector<std::string> lines;
    REQUIRE(!runner.logs("base", 200, &lines));
    REQUIRE(!lines.empty());
    CHECK(lines.back().find("exits after the checkpoint") == 0);
    // The process contract gives the child the app's process id.
    bool app_pid = false;
    for (const auto& l : lines) app_pid = app_pid || l.find("for the app " + std::to_string(::getpid())) != std::string::npos;
    CHECK(app_pid);
    cb::RunEntry stopped;
    REQUIRE(!runner.stop(fork.id, 30, &stopped));
    REQUIRE(runner.wait_for(state_is(fork.id, "exited")));
    CHECK(runner.running_pids().empty());
}

TEST_CASE("runner: output.log moves to output.log.1 at its size limit, and run.logs reads both") {
    Workspace w("runner_output_limit");
    // The release fault used 64 KiB. The measured 3,000 rows with 90 padding
    // bytes and "done" give 306,005 bytes, past the 256 KiB run.logs tail.
    // Seed the real log directly because the held runner cannot drain a full
    // pipe. Both inherited streams must still work after the rename.
    std::ofstream(w.ws + "/scripts/noisy.py")
        << R"py(import os, signal, sys
with open(os.path.join(os.environ['CALIPER_RUN_DIR'], 'output.log'), 'a') as log:
    for i in range(3000):
        print('line %05d ' % i + 'x' * 90, file=log)
    print('done', file=log)
signal.raise_signal(signal.SIGSTOP)
print('later stdout', flush=True)
print('later stderr', file=sys.stderr, flush=True)
signal.raise_signal(signal.SIGSTOP)
print('at exit', flush=True)
)py";
    // One pass sees the oversized log. The next sees the resumed child's
    // writes. Observe each result before the runner can take another pass.
    PassGate rotate, append;
    rotate.close_at = append.close_at = 1;
    std::string out;
    struct RunEnd final : cb::EventSink {
        caliper_test::PublishedLine marker, appended;
        std::promise<cb::Event> end;
        std::uint64_t seq = 0;
        std::uint64_t push(cb::Event event) override {
            const auto& state = event.fields.at("state");
            if (state == "exited" || state == "failed") {
                marker.failed();
                appended.failed();
                end.set_value(std::move(event));
            }
            return ++seq;
        }
    } events;
    cr::ModelRunner::Options o;
    o.workspace = w.ws;
    o.python = w.python.empty() ? "python3" : w.python;
    o.output_limit_bytes = 64 * 1024;
    std::streamoff next_line = 0;
    o.before_pass = [&, first = true, rotating = true]() mutable {
        if (std::exchange(first, false)) return rotate.before_pass();
        if (std::exchange(rotating, false)) {
            events.marker.published(out);
            return append.before_pass();
        }
        events.appended.published(out, next_line);
    };
    cr::ModelRunner runner(o);
    runner.set_event_sink(&events);
    struct Opener {
        PassGate& rotate;
        PassGate& append;
        ~Opener() { rotate.open(); append.open(); }   // shutdown joins the runner even on failure
    } opener{rotate, append};
    cb::RunStartRequest r;
    r.script_path = w.ws + "/scripts/noisy.py";
    r.script = "scripts/noisy.py";
    cb::RunEntry e;
    REQUIRE(!runner.start(r, &e));
    out = w.ws + "/runs/" + e.id + "/output.log";
    const auto pids = runner.running_pids();
    REQUIRE(pids.size() == 1);
    REQUIRE(wait_for_child_stop(pids.front()));
    const auto original = read_file(out);
    REQUIRE(original.size() > o.output_limit_bytes);
    const auto last = "line 02999 " + std::string(90, 'x');
    REQUIRE(original.find(last + "\ndone\n") != std::string::npos);
    // An open reader pins the old file across publication. In-place
    // truncation destroys its contents even if a later marker write succeeds.
    std::ifstream before(out, std::ios::binary);
    REQUIRE(before.is_open());
    std::string prefix;
    SUBCASE("a failed backup leaves the current log intact") {
        // A nonempty directory cannot be replaced by a file, even as root.
        REQUIRE(fs::create_directory(out + ".1"));
        std::ofstream(out + ".1/keep") << "keep";
        prefix = original;
        rotate.open();
        CHECK(events.marker.wait() == original.substr(0, original.find('\n')));
        CHECK((read_file(out) == original));
        CHECK(read_file(out + ".1/keep") == "keep");
    }
    SUBCASE("live readers see the old file or the complete marker") {
        const std::string marker = "caliper: output.log reached " + std::to_string(o.output_limit_bytes) +
            " bytes, so the runner moved its lines to output.log.1, which keeps only the latest such part, "
            "and output.log starts again here";
        prefix = marker + "\n";
        rotate.open();
        REQUIRE(events.marker.wait() == marker);
        REQUIRE(runner.running_pids() == pids);
        std::ostringstream held;
        held << before.rdbuf();
        CHECK(held.str().size() == original.size());
        CHECK((held.str() == original));
        CHECK((read_file(out + ".1") == original));
        // Child output and its copy are private to the owner on POSIX.
        const auto owner_only = fs::perms::owner_read | fs::perms::owner_write;
        CHECK((fs::status(out).permissions() & fs::perms::all) == owner_only);
        CHECK((fs::status(out + ".1").permissions() & fs::perms::all) == owner_only);
        CHECK(read_file(out) == prefix);
        CHECK(fs::file_size(out) <= o.output_limit_bytes);
        // At the documented run.logs maximum the final rows of the copy
        // must precede the marker, before the child sends its next lines.
        constexpr int count = 200;
        std::vector<std::string> lines;
        REQUIRE(!runner.logs(e.id, count, &lines));
        REQUIRE(lines.size() == count);
        CHECK(lines[count - 3] == last);
        CHECK(lines[count - 2] == "done");
        CHECK(lines.back() == marker);
    }
    REQUIRE(::kill(pids.front(), SIGCONT) == 0);
    REQUIRE(wait_for_child_stop(pids.front()));
    next_line = static_cast<std::streamoff>(prefix.size());
    append.open();
    REQUIRE(events.appended.wait() == "later stdout");
    CHECK(runner.running_pids() == pids);
    const std::string later = "later stdout\nlater stderr\n";
    CHECK((read_file(out) == prefix + later));
    // Release the child only after both streams reached the current path.
    REQUIRE(::kill(pids.front(), SIGCONT) == 0);
    const auto end = events.end.get_future().get();
    REQUIRE(end.fields.at("state") == "exited");
    CHECK(runner.running_pids().empty());
    // The terminal event must include the child's last write.
    CHECK((read_file(out) == prefix + later + "at exit\n"));
    if (prefix != original) CHECK((read_file(out + ".1") == original));
}

namespace {

// The fixture keeps step 1 and each fifth step. A fork at 17 must see 15 and the next checkpoint, 20.
void start_parent(StandIn& t) {
    cb::RunEntry base;
    REQUIRE(!t.runner.start(t.w.start({"100000", "0.02"}, json::object(), "base"), &base));
    REQUIRE(t.runner.wait_for(state_is("base", "running")));
    const auto kept = fs::path(t.w.ws) / "runs/base/kept";
    REQUIRE(t.runner.wait_for([&](const auto&) {
        return fs::is_regular_file(kept / "checkpoint-1.json") && fs::is_regular_file(kept / "checkpoint-15.json") &&
               fs::is_regular_file(kept / "checkpoint-20.json");
    }));
}

json one_ablate() {
    return json::array({json{{"point", "blocks.1.attn#2"}, {"op", "ablate"}}});
}

bool has_line(const std::vector<std::string>& lines, const std::string& part) {
    return std::any_of(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(part) != std::string::npos; });
}

}  // namespace

TEST_CASE("runner: a fork with a step starts at once from the newest kept checkpoint at or before it") {
    if (std::string(CALIPER_RUNNER_TEST_PYTHON).empty()) {
        MESSAGE("skipped: the build names no Python that imports Caliper LIB");
        return;
    }
    StandIn t("runner_fork_at_step");
    cr::ModelRunner& runner = t.runner;
    start_parent(t);
    cb::RunForkRequest fr;
    fr.parent = "base";
    fr.step = 17;
    fr.interventions = one_ablate();
    cb::RunEntry fork;
    // A scheduled fork must wait, even though checkpoint 15 can serve a normal fork at 17.
    fr.require_exact_step = true;
    CHECK(runner.fork(fr, &fork).code == cb::kRunNotReady);
    CHECK(runner.list().size() == 1);
    SUBCASE("ordinary fork uses the previous checkpoint") { fr.require_exact_step = false; }
    SUBCASE("exact fork resumes the checkpoint at its real step") { fr.step = 15; }
    REQUIRE(!runner.fork(fr, &fork));
    CHECK(fork.parent == std::optional<std::string>("base"));
    REQUIRE(runner.wait_for(state_is(fork.id, "running")));
    CHECK(fs::is_regular_file(t.w.ws + "/runs/" + fork.id + "/resume-15.json"));
    // The loss source starts after 15 NaN values, as the step of the kept checkpoint.
    REQUIRE(runner.wait_for([&](const auto&) {
        return values_of(runner, "run:" + fork.id + "/loss").size() > 15;
    }));
    const std::vector<float> forked = values_of(runner, "run:" + fork.id + "/loss");
    REQUIRE(forked.size() > 15);
    for (std::size_t i = 0; i < 15; ++i) CHECK(std::isnan(forked[i]));
    CHECK_FALSE(std::isnan(forked[15]));
    std::vector<std::string> lines;
    REQUIRE(!runner.logs(fork.id, 200, &lines));
    CHECK(has_line(lines, "resumed from resume-15.json at step 15"));
    CHECK(has_line(lines, "interventions [{\"op\":\"ablate\",\"point\":\"blocks.1.attn#2\"}]"));
    cb::RunEntry stopped;
    REQUIRE(!runner.stop(fork.id, 30, &stopped));
    REQUIRE(!runner.stop("base", 30, &stopped));
    REQUIRE(runner.wait_for(state_is(fork.id, "exited")));
    REQUIRE(runner.wait_for(state_is("base", "exited")));
    CHECK(runner.running_pids().empty());
}

TEST_CASE("runner: a fork before the oldest kept checkpoint or with an until_step that it reaches is refused") {
    if (std::string(CALIPER_RUNNER_TEST_PYTHON).empty()) {
        MESSAGE("skipped: the build names no Python that imports Caliper LIB");
        return;
    }
    StandIn t("runner_fork_refused");
    cr::ModelRunner& runner = t.runner;
    start_parent(t);
    cb::RunEntry out;
    cb::RunForkRequest fr;
    fr.parent = "base";
    fr.step = 0;
    cb::Error e = runner.fork(fr, &out);
    CHECK(e.code == cb::kRunNotReady);
    CHECK(e.message.find("oldest kept checkpoint is at step 1") != std::string::npos);
    CHECK_FALSE(fs::exists(t.w.ws + "/runs/stand-in-run-1"));
    std::size_t folders = 0;
    for (const auto& f : fs::directory_iterator(t.w.ws + "/runs")) folders += f.is_directory() ? 1 : 0;
    CHECK(folders == 1);   // only the parent's

    fr.step = 17;
    fr.interventions = json::array({json{{"point", "blocks.1.attn#2"}, {"op", "ablate"}, {"until_step", std::uint64_t(15)}}});
    e = runner.fork(fr, &out);
    CHECK(e.code == cb::kInterveneBadRange);
    folders = 0;
    for (const auto& f : fs::directory_iterator(t.w.ws + "/runs")) folders += f.is_directory() ? 1 : 0;
    CHECK(folders == 1);
    cb::RunEntry stopped;
    REQUIRE(!runner.stop("base", 30, &stopped));
    REQUIRE(runner.wait_for(state_is("base", "exited")));
    CHECK(runner.running_pids().empty());
}

TEST_CASE("runner: a symbolic link among the kept checkpoints is never used for a fork") {
    if (std::string(CALIPER_RUNNER_TEST_PYTHON).empty()) {
        MESSAGE("skipped: the build names no Python that imports Caliper LIB");
        return;
    }
    StandIn t("runner_fork_symlink");
    cr::ModelRunner& runner = t.runner;
    start_parent(t);
    const std::string real = t.w.ws + "/runs/base/other-checkpoint.json";
    {
        std::ofstream f(real);
        f << R"({"step": 16, "loss": 1.0, "params": {"lr": 0.05}})";
    }
    std::error_code ec;
    fs::create_symlink(real, t.w.ws + "/runs/base/kept/checkpoint-16.json", ec);
    REQUIRE_MESSAGE(!ec, ec.message());
    cb::RunForkRequest fr;
    fr.parent = "base";
    fr.step = 17;
    cb::RunEntry fork;
    REQUIRE(!runner.fork(fr, &fork));
    REQUIRE(runner.wait_for(state_is(fork.id, "running")));
    CHECK(fs::is_regular_file(t.w.ws + "/runs/" + fork.id + "/resume-15.json"));
    CHECK_FALSE(fs::exists(t.w.ws + "/runs/" + fork.id + "/resume-16.json"));
    std::vector<std::string> lines;
    REQUIRE(!runner.logs(fork.id, 200, &lines));
    CHECK(has_line(lines, "resumed from resume-15.json at step 15"));
    cb::RunEntry stopped;
    REQUIRE(!runner.stop(fork.id, 30, &stopped));
    REQUIRE(!runner.stop("base", 30, &stopped));
    REQUIRE(runner.wait_for(state_is(fork.id, "exited")));
    REQUIRE(runner.wait_for(state_is("base", "exited")));
    CHECK(runner.running_pids().empty());
}

TEST_CASE("runner: semantic probe metadata survives the managed connection") {
    const std::string pythonpath = std::getenv("PYTHONPATH") ? std::getenv("PYTHONPATH") : "";
    Workspace workspace("probe-metadata");
    // Retain an external CPU guard before the checkout path in child processes.
    if (!pythonpath.empty()) setenv("PYTHONPATH", pythonpath.c_str(), 1);
    REQUIRE(!workspace.python.empty());
    const json expected = caliper_test::probe_descriptors();
    std::ofstream script(workspace.ws + "/scripts/stand_in_run.py");
    script << "import json, os, threading\nfrom pathlib import Path\nimport torch\nimport caliper\n"
              "from caliper._controls import CONTROLS\n"
              "from caliper import _net_programs\n"
              "class Descriptors:\n"
              "    def points(self, unused):\n"
              "        return json.loads(" << json(expected.dump()).dump() << ")\n"
              "fixture = torch.nn.Module().to('cpu')\n"
              "CONTROLS.interventions_on(fixture, adapter=Descriptors())\n"
              // Announce the watch capability without a program manager or device.
              "_net_programs.enable()\n"
              "done = threading.Event()\n"
              "caliper.action('caliper.stop', done.set)\n"
              "server = caliper.serve(control=True)\n"
              "Path(os.environ['" << caliper_env::kRunLinkFile << "']).write_text(server._control_url)\n"
              "while not done.is_set():\n"
              "    with CONTROLS.cond:\n"
              "        CONTROLS.cond.wait_for(lambda: CONTROLS.queue)\n"
              "    caliper.step()\n"
              "caliper.close()\n"
              "_net_programs.disable()\n";
    script.close();
    cr::ModelRunner::Options options;
    options.workspace = workspace.ws;
    options.python = workspace.python;
    cr::ModelRunner runner(options);
    struct Guard { cr::ModelRunner& runner; ~Guard() { runner.shutdown(); } } guard{runner};
    cb::RunEntry entry;
    REQUIRE(!runner.start(workspace.start({}, json::object(), "probe-metadata"), &entry));
    REQUIRE(runner.wait_for(state_is(entry.id, "running")));
    cb::Error error;
    auto* control = runner.control_of(entry.id, &error);
    REQUIRE(control);
    REQUIRE(runner.wait_for([&](const auto&) { return control->intervention_points().size() == expected.size(); }));
    CHECK(runner.intervention_points(entry.id).size() == expected.size());
    auto opened = cb::Session::open(caliper_test::format_checks, workspace.ws);
    REQUIRE(opened.session);
    opened.session->set_run_control(control);
    cb::CommandInvocation command;
    command.name = "intervene.points";
    command.args = json::object();
    command.origin = cb::CommandOrigin::mcp;
    const auto reply = opened.session->invoke(command);
    REQUIRE_MESSAGE(reply.ok, reply.error.message);
    CHECK(reply.result().at("points") == expected);
    const auto* descriptor = cb::find_command_descriptor(command.name);
    REQUIRE(descriptor);
    CHECK(cb::validate_command_value(descriptor->result, reply.result()).ok());
}

TEST_CASE("runner: intervention discriminators survive the managed route") {
    namespace wire = caliper_net::wire;
    caliper_net::Server server;
    std::string why;
    REQUIRE(server.listen(0, &why));
    Workspace workspace("intervention-discriminators");
    REQUIRE(!workspace.python.empty());
    // The child supplies the process contract. The native fixture serves the wire.
    std::ofstream script(workspace.ws + "/scripts/discriminator_fixture.py");
    script << "import os, threading\nfrom pathlib import Path\n"
              "print('fixture_pid=' + str(os.getpid()), flush=True)\n"
              "Path(os.environ['" << caliper_env::kRunLinkFile << "']).write_text('ws://127.0.0.1:"
           << server.port() << "/v3/stream?token=native_fixture_0123456789')\n"
              "threading.Event().wait()\n";
    script.close();
    cr::ModelRunner::Options options;
    options.workspace = workspace.ws;
    options.python = workspace.python;
    cr::ModelRunner runner(options);
    struct ExitEvidence {
        cr::ModelRunner& runner;
        std::string workspace;
        ~ExitEvidence() {
            runner.shutdown();
            json result = json::array();
            for (const auto& run : runner.list())
                result.push_back({{"state", run.state}, {"exit_code", run.exit_code ? json(*run.exit_code) : json()}});
            std::ofstream(workspace + "/fixture-exit.json") << result.dump() << '\n';
        }
    } evidence{runner, workspace.ws};
    const auto records = caliper_test::intervention_records();
    const auto controls = caliper_test::intervention_controls(records);
    cb::RunEntry entry;
    auto request = workspace.start({}, json::object(), "discriminator-fixture");
    request.script = "scripts/discriminator_fixture.py";
    request.script_path = workspace.ws + "/" + request.script;
    REQUIRE(runner.start(request, &entry).ok());
    std::vector<wire::Control> received;
    const auto pump = [&] {
        for (auto& event : server.poll(0)) {
            if (event.type == caliper_net::Event::Type::Request) REQUIRE(server.accept(event.conn));
            if (event.type != caliper_net::Event::Type::Message) continue;
            wire::Message message;
            REQUIRE(wire::decode(event.data.data(), event.data.size(), &message).ok());
            const auto send = [&](const wire::Message& outgoing) {
                std::vector<std::uint8_t> bytes;
                REQUIRE(wire::encode(outgoing, &bytes));
                REQUIRE(server.send(event.conn, bytes.data(), bytes.size()));
            };
            if (std::holds_alternative<wire::Hello>(message)) {
                wire::Welcome welcome;
                welcome.role = CALIPER_NET_ROLE_PRODUCER;
                welcome.session = wire::Identity{"discriminator-fixture", "fixture.py", 1, 1}.to_json();
                welcome.capabilities = {CALIPER_NET_CAP_CONTROLS, CALIPER_NET_CAP_INTERVENTIONS};
                welcome.control = true;
                send(welcome);
                send(controls);
            } else if (const auto* control = std::get_if<wire::Control>(&message)) {
                received.push_back(*control);
            }
        }
    };
    const auto until = [&](const std::function<bool()>& ready) {
        while (!ready()) pump();
    };
    cb::RunControl* control = nullptr;
    until([&] {
        cb::Error error;
        control = runner.control_of(entry.id, &error);
        return control && control->state().control && control->interventions_supported();
    });
    auto opened = cb::Session::open(caliper_test::format_checks, workspace.ws);
    REQUIRE(opened.session);
    opened.session->set_run_control(control);
    const auto interventions = caliper_test::check_intervention_records(*control, *opened.session, records);
    for (const auto& intervention : interventions) REQUIRE(control->intervene_set(intervention).ok());
    until([&] { return received.size() == interventions.size(); });
    for (std::size_t index = 0; index < received.size(); ++index) {
        CHECK(received[index].op == "intervene");
        CHECK(json::parse(received[index].intervene.dump()).at("set") == cb::intervention_set_spec(interventions[index]));
    }
    runner.shutdown();
    CHECK(runner.running_pids().empty());
    const auto ended = runner.list();
    REQUIRE(ended.size() == 1);
    REQUIRE(ended[0].exit_code);
}

TEST_CASE("runner: interpretation uses the managed connection without attachment") {
    Workspace w("interpretation");
    if (const char* python = std::getenv(caliper_env::kInterpretPython)) w.python = python;
    REQUIRE(!w.python.empty());
    std::ofstream script(w.ws + "/scripts/stand_in_run.py");
    script << R"PY(import os
from pathlib import Path
import caliper
from caliper._controls import CONTROLS
from caliper.interp._service import register_service
service = register_service()
server = caliper.serve(control=True)
Path(os.environ[")PY" << caliper_env::kRunLinkFile << R"PY("]).write_text(server._control_url)
while True:
    with CONTROLS.cond:
        CONTROLS.cond.wait_for(lambda: service.pending)
    caliper.step()
)PY";
    script.close();
    cr::ModelRunner::Options options;
    options.workspace = w.ws;
    options.python = w.python;
    cr::ModelRunner runner(options);
    struct Guard { cr::ModelRunner& runner; ~Guard() { runner.shutdown(); } } guard{runner};
    cb::RunEntry entry;
    REQUIRE(!runner.start(w.start({}, json::object(), "interpretation"), &entry));
    REQUIRE(runner.wait_for(state_is(entry.id, "running")));
    cb::Error error;
    auto* control = runner.control_of(entry.id, &error);
    REQUIRE(control);
    REQUIRE(runner.wait_for([&](const auto&) { return control->state().control; }));
    auto output = control->interpret("trace.status", json::object(), 0);
    REQUIRE(!output.error);
    const auto request = output.result.at("request_id").get<std::uint32_t>();
    REQUIRE(runner.wait_for([&](const auto&) {
        output = control->interpret("trace.status", json::object(), request);
        return output.error || !output.result.at("pending").get<bool>();
    }));
    REQUIRE(!output.error);
    CHECK(output.result.at("result").at("state") == "idle");
    output = control->interpret("feature.dictionary", json::object(), 0);
    REQUIRE(!output.error);
    const auto missing = output.result.at("request_id").get<std::uint32_t>();
    REQUIRE(runner.wait_for([&](const auto&) {
        output = control->interpret("feature.dictionary", json::object(), missing);
        return static_cast<bool>(output.error);
    }));
    CHECK(output.error.code == "interpret.missing_dictionary");
    CHECK(control->interpret("trace.read", json::object(), request).error.code == "interpret.unknown_request");
}

TEST_CASE("runner: interpretation final replies survive reordered transport replies") {
    Workspace w("interpretation-replies");
    if (const char* python = std::getenv(caliper_env::kInterpretPython)) w.python = python;
    REQUIRE(!w.python.empty());
    std::ofstream script(w.ws + "/scripts/stand_in_run.py");
    script << R"PY(import os
import threading
from pathlib import Path
import caliper
from caliper import _wire
from caliper._controls import CONTROLS
from caliper.interp._service import register_service
register_service()
original = CONTROLS._on_control

def reordered(route, conn, meta, **kwargs):
    if meta["op"] != "interpret":
        return original(route, conn, meta, **kwargs)
    rid = meta["request_id"]
    method = meta["interpretation"]["method"]
    # These deferred frames follow the final reply returned to the sender.
    route._reply(conn, _wire.ControlReply(rid, "interpret", "queued").to_meta())
    route._reply(conn, _wire.ControlReply(rid, "interpret", "error",
        error={"code": "interpret.closed", "message": "late duplicate"}).to_meta())
    if method == "feature.dictionary":
        return _wire.ControlReply(rid, "interpret", "error",
            error={"code": "interpret.missing_dictionary", "message": "fixture refusal"}).to_meta()
    return _wire.ControlReply(rid, "interpret", "ok", result={"state": "idle"}).to_meta()

CONTROLS._on_control = reordered
server = caliper.serve(control=True)
Path(os.environ[")PY" << caliper_env::kRunLinkFile << R"PY("]).write_text(server._control_url)
threading.Event().wait()
)PY";
    script.close();
    cr::ModelRunner::Options options;
    options.workspace = w.ws;
    options.python = w.python;
    cr::ModelRunner runner(options);
    struct Guard { cr::ModelRunner& runner; ~Guard() { runner.shutdown(); } } guard{runner};
    cb::RunEntry entry;
    REQUIRE(!runner.start(w.start({}, json::object(), "interpretation-replies"), &entry));
    REQUIRE(runner.wait_for(state_is(entry.id, "running")));
    cb::Error error;
    auto* control = runner.control_of(entry.id, &error);
    REQUIRE(control);
    REQUIRE(runner.wait_for([&](const auto&) { return control->state().control; }));
    std::vector<std::pair<std::string, std::uint32_t>> requests;
    for (const auto* method : {"trace.status", "feature.dictionary", "trace.read"}) {
        auto output = control->interpret(method, json::object(), 0);
        REQUIRE(!output.error);
        const auto request = output.result.at("request_id").get<std::uint32_t>();
        requests.emplace_back(method, request);
        REQUIRE(runner.wait_for([&](const auto&) {
            output = control->interpret(method, json::object(), request);
            return output.error || !output.result.at("pending").get<bool>();
        }));
    }
    // The third reply fences the late frames for the first two requests.
    auto success = control->interpret(requests[0].first, json::object(), requests[0].second);
    REQUIRE(!success.error);
    CHECK_FALSE(success.result.at("pending").get<bool>());
    CHECK(success.result.at("result").at("state") == "idle");
    auto refused = control->interpret(requests[1].first, json::object(), requests[1].second);
    CHECK(refused.error.code == "interpret.missing_dictionary");
}

TEST_CASE("runner: native inference keeps prompts out of arguments and excludes shadow packages") {
    Workspace w("inference-entry");
    if (const char* python = std::getenv(caliper_env::kInterpretPython)) w.python = python;
    REQUIRE(!w.python.empty());
    std::string installation;
    bool check_fork = false;
    SUBCASE("installed package") { installation = "installed"; }
    SUBCASE("editable package") { installation = "editable"; }
    SUBCASE("editable package fork") { installation = "editable"; check_fork = true; }
    cr::ChildSpec setup;
    setup.program = w.python;
    setup.args = {(fs::path(CALIPER_RUNNER_STAND_IN).parent_path() / "inference_probe.py").u8string(),
                  w.ws, CALIPER_RUNNER_PYTHONPATH, installation};
    setup.env = cr::current_environment();
    setup.output = w.ws + "/setup.log";
    std::string error;
    auto child = cr::start_child(setup, &error);
    REQUIRE_MESSAGE(child, error);
    std::int64_t code = 0;
    REQUIRE(child->wait(&code));
    REQUIRE_MESSAGE(code == 0, read_file(setup.output));

    struct Environment {
        std::vector<std::pair<std::string, std::optional<std::string>>> values;
        void set(const std::string& name, const std::string& value) {
            const char* old = std::getenv(name.c_str());
            values.emplace_back(name, old ? std::optional<std::string>(old) : std::nullopt);
            setenv(name.c_str(), value.c_str(), 1);
        }
        ~Environment() {
            for (const auto& [name, value] : values) {
                if (value) setenv(name.c_str(), value->c_str(), 1);
                else unsetenv(name.c_str());
            }
        }
    } environment;
    environment.set("PYTHONPATH", w.ws + "/shadow-path");
    environment.set(caliper_env::kRunPrompt, "stale inherited prompt");
    environment.set(caliper_env::kRunPython, "");
    cr::ModelRunner::Options options;
    options.workspace = w.ws;
    cr::ModelRunner runner(options);
    struct Guard { cr::ModelRunner& runner; ~Guard() { runner.shutdown(); } } guard{runner};
    cb::RunStartRequest request;
    request.kind = "inference";
    request.id = "inference-probe";
    request.model = "fixture model";
    request.dictionary = "fixture dictionary";
    request.prompt = u8"native prompt marker: 'quotes' \"double\" $value $(literal)\n\u03bb";
    request.params = json{{"prompt", "parameter override"}};
    const std::string hold = w.ws + "/hold-inference";
    struct ProbeLock {
        int fd = -1;
        ~ProbeLock() { if (fd >= 0) ::close(fd); }
    } probe;
    if (check_fork) {
        probe.fd = ::open(hold.c_str(), O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC, 0600);
        REQUIRE(probe.fd >= 0);
        REQUIRE(::flock(probe.fd, LOCK_EX) == 0);
        environment.set(caliper_env::kTestInferenceHold, hold);
    }
    cb::RunEntry entry;
    REQUIRE(!runner.start(request, &entry));
    // Fork while the parent is live. Child exit commits the complete output of each probe.
    cb::RunEntry child_entry;
    cb::RunForkRequest fork;
    if (check_fork) {
        const auto kept = fs::path(w.ws) / "runs" / entry.id / "kept";
        fs::create_directory(kept);
        std::ofstream(kept / "checkpoint-3.json") << "{}";
        fork.parent = entry.id;
        fork.step = 3;
        fork.params = {{"prompt", "fork parameter override"}};
        fork.interventions = one_ablate();
        const auto fork_error = runner.fork(fork, &child_entry);
        REQUIRE_MESSAGE(!fork_error, fork_error.code << ": " << fork_error.message);
        // A late probe sees no file. Release both probes that already opened it.
        REQUIRE(fs::remove(hold));
        REQUIRE(::flock(probe.fd, LOCK_UN) == 0);
        REQUIRE(runner.wait_for(state_is(child_entry.id, "exited")));
    }
    REQUIRE(runner.wait_for(state_is(entry.id, "exited")));
    const auto observed = json::parse(read_file(w.ws + "/runs/" + entry.id + "/output.log"));
    CHECK(observed.at("prompt_sha256") == "014352fd1b6ffba4ae7b72f3282b141b682998315ed1cfb7d38dc7e51d693bc5");
    CHECK(observed.at("model") == request.model);
    CHECK(observed.at("dictionary") == request.dictionary);
    CHECK(observed.at("params") == json{{"prompt_sha256", "49c55f34c6fd4deb504e86b271408e6a2eafd912d87c56a2786a984bf40c2f8c"}});
    CHECK(observed.at("prompt_removed") == true);
    CHECK(observed.at("executable") == w.ws + "/.venv/bin/python");
    const auto arguments = observed.at("original_argv").get<std::vector<std::string>>();
    CAPTURE(observed.at("original_argv").dump());
    REQUIRE(!arguments.empty());
    const std::vector<std::string> interpreter_options(arguments.begin() + 1, arguments.end());
    std::vector<std::string> expected{"-E", "-P", "-u", "-m", "caliper.interp._entry",
                                     "--model=" + request.model, "--dictionary=" + request.dictionary};
    CHECK(interpreter_options == expected);
    for (const char* key : {"original_argv", "argv"}) {
        CHECK(observed.at(key).dump().find("native prompt marker") == std::string::npos);
        CHECK(observed.at(key).dump().find("--prompt") == std::string::npos);
    }
    if (check_fork) {
        const auto forked = json::parse(read_file(w.ws + "/runs/" + child_entry.id + "/output.log"));
        CHECK(forked.at("original_argv") == observed.at("original_argv"));
        CHECK(forked.at("prompt_sha256") == observed.at("prompt_sha256"));
        CHECK(forked.at("params") == json{{"prompt_sha256", "39b4e34992ee0d750716c80183a045d7d99a989cf5531fcae01b3f582c0454df"}});
        CHECK(forked.at("prompt_removed") == true);
        CHECK(forked.at("parent") == entry.id);
        CHECK(forked.at("resume") == w.ws + "/runs/" + child_entry.id + "/resume-3.json");
        CHECK(forked.at("interventions") == fork.interventions);
    }
    CHECK(runner.running_pids().empty());

    if (check_fork) return;
    auto script = w.start({"ordinary script argument"}, json::object(), "script-probe");
    script.script = "script_probe.py";
    script.script_path = w.ws + "/script_probe.py";
    REQUIRE(!runner.start(script, &entry));
    REQUIRE(runner.wait_for(state_is(entry.id, "exited")));
    const auto ordinary = json::parse(read_file(w.ws + "/runs/" + entry.id + "/output.log"));
    CHECK(ordinary.at("argv") == script.args);
    CHECK(ordinary.at("value") == "script path retained");
    CHECK(ordinary.at("prompt_removed") == true);
    CHECK(runner.running_pids().empty());
}

TEST_CASE("runner: RunConnection subscribes to heatmap and image views and keeps bounded stamped history") {
    namespace wire = caliper_net::wire;
    caliper_net::Server server;
    std::string why;
    REQUIRE(server.listen(0, &why));
    // Per-view cap of 3 snapshots, per-run cap of 64 bytes (4 snapshots of 16 bytes each across all views).
    cr::RunConnection connection(256, 3, 64);
    REQUIRE(connection.open("ws://127.0.0.1:" + std::to_string(server.port()) +
                            "/v3/stream?token=snapshot_fixture_0123456789", &why));
    caliper_net::ConnId peer = 0;
    bool hello_has_timelines = false;
    std::map<std::string, wire::Subscribe> subs;
    std::vector<std::uint32_t> unsubscribed;
    std::uint32_t pong = 0;
    const std::string prefix = "probe.class_separation.logits_history.";
    const std::vector<std::string> ordinary{prefix + "summary", prefix + "512.0", prefix + "64.0", prefix + "64.1"};
    std::vector<std::string> probe_columns;
    for (std::size_t col = 0; col < caliper_live::kProbeClasses; ++col)
        probe_columns.push_back(prefix + "128." + std::to_string(col));

    const auto send = [&](const wire::Message& message) {
        std::vector<std::uint8_t> bytes;
        REQUIRE(wire::encode(message, &bytes));
        REQUIRE(server.send(peer, bytes.data(), bytes.size()));
    };
    const auto send_views = [&](bool step_listed) {
        wire::Views views;
        views.session = "snap-fixture";
        const auto add_view = [&](const std::string& name, int64_t kind) {
            caliper_net::Json v = caliper_net::Json::object();
            v.set("id", views.views.size() + 1);
            v.set("name", name);
            v.set("kind", kind);
            v.set("sources", caliper_net::Json::array());
            views.views.push(std::move(v));
        };
        add_view("loss", CALIPER_NET_KIND_SERIES);
        add_view("lora_norms", CALIPER_NET_KIND_HEATMAP);
        add_view("sample", CALIPER_NET_KIND_IMAGE);
        for (const auto& name : ordinary) add_view(name, CALIPER_NET_KIND_SERIES);
        for (const auto& name : probe_columns) add_view(name, CALIPER_NET_KIND_SERIES);
        if (step_listed) {
            views.timelines = caliper_net::Json::array();
            caliper_net::Json step = caliper_net::Json::object();
            step.set("name", "step");
            step.set("kind", CALIPER_NET_TIMELINE_SEQUENCE);
            caliper_net::Json time = caliper_net::Json::object();
            time.set("name", "time");
            time.set("kind", CALIPER_NET_TIMELINE_TIME);
            views.timelines.push(std::move(step));
            views.timelines.push(std::move(time));
        }
        send(views);
    };
    const auto pump = [&] {
        connection.poll(0);
        for (auto& event : server.poll(0)) {
            if (event.type == caliper_net::Event::Type::Request) REQUIRE(server.accept(event.conn));
            if (event.type != caliper_net::Event::Type::Message) continue;
            peer = event.conn;
            wire::Message message;
            REQUIRE(wire::decode(event.data.data(), event.data.size(), &message).ok());
            if (const auto* hello = std::get_if<wire::Hello>(&message)) {
                hello_has_timelines = std::find(hello->capabilities.begin(), hello->capabilities.end(),
                                                CALIPER_NET_CAP_TIMELINES) != hello->capabilities.end();
                wire::Welcome welcome;
                welcome.role = CALIPER_NET_ROLE_PRODUCER;
                welcome.session = wire::Identity{"snap-fixture", "fixture.py", 1, 1}.to_json();
                welcome.capabilities = {CALIPER_NET_CAP_CONTROLS, CALIPER_NET_CAP_TIMELINES};
                welcome.control = true;
                send(welcome);

                send_views(true);
            } else if (const auto* sub = std::get_if<wire::Subscribe>(&message)) {
                subs[sub->view] = *sub;
            } else if (const auto* unsub = std::get_if<wire::Unsubscribe>(&message)) {
                unsubscribed.push_back(unsub->sub);
            } else if (const auto* reply = std::get_if<wire::Pong>(&message)) {
                pong = reply->nonce;
            }
        }
        connection.poll(0);
    };
    const auto until = [&](const std::function<bool()>& ready) {
        while (!ready()) pump();
    };
    const auto sync_wire = [&](std::uint32_t nonce) {
        send(wire::Ping{nonce});
        until([&] { return pong == nonce; });
    };

    until([&] { return subs.count("loss") != 0; });
    sync_wire(7);
    CHECK(subs.size() == 3 + ordinary.size());
    for (const auto& name : ordinary) REQUIRE(subs.count(name) == 1);
    for (const auto& name : probe_columns) CHECK(subs.count(name) == 0);
    CHECK(hello_has_timelines);
    REQUIRE(subs.count("loss") == 1);
    REQUIRE(subs.count("lora_norms") == 1);
    REQUIRE(subs.count("sample") == 1);
    CHECK(subs.at("lora_norms").max_rate.has_value());
    CHECK(subs.at("sample").max_rate.has_value());

    std::uint64_t seq = 1;
    const auto send_heatmap = [&](const std::vector<float>& vals, std::vector<int64_t> shape,
                                  std::optional<std::int64_t> step) {
        wire::Snapshot sn;
        sn.sub = subs.at("lora_norms").sub;
        sn.view = "lora_norms";
        sn.seq = seq++;
        sn.stamp_ns = seq * 1000;
        sn.kind = CALIPER_NET_KIND_HEATMAP;
        sn.data = wire::Section::make("data", CALIPER_NET_DTYPE_F32, std::move(shape),
                                      vals.data(), vals.size() * sizeof(float));
        std::int64_t stamp_buf[2] = {step.value_or(CALIPER_NET_STAMP_ABSENT), static_cast<std::int64_t>(sn.stamp_ns)};
        if (step) {
            sn.stamp = wire::Section::make("stamp", CALIPER_NET_DTYPE_I64, {2}, stamp_buf, sizeof(stamp_buf));
        }
        send(sn);
    };
    const auto send_image = [&](const std::vector<std::uint8_t>& px, std::vector<int64_t> shape,
                                std::optional<std::int64_t> step) {
        wire::Snapshot sn;
        sn.sub = subs.at("sample").sub;
        sn.view = "sample";
        sn.seq = seq++;
        sn.stamp_ns = seq * 1000;
        sn.kind = CALIPER_NET_KIND_IMAGE;
        sn.data = wire::Section::make("data", CALIPER_NET_DTYPE_U8, std::move(shape), px.data(), px.size());
        std::int64_t stamp_buf[2] = {step.value_or(CALIPER_NET_STAMP_ABSENT), static_cast<std::int64_t>(sn.stamp_ns)};
        if (step) {
            sn.stamp = wire::Section::make("stamp", CALIPER_NET_DTYPE_I64, {2}, stamp_buf, sizeof(stamp_buf));
        }
        send(sn);
    };

    // 1. Unstamped snapshot updates latest without entering history.
    send_heatmap({1.0f, 2.0f, 3.0f, 4.0f}, {2, 2}, std::nullopt);
    sync_wire(1);
    REQUIRE(connection.snapshots().count("lora_norms") == 1);
    {
        const auto& s = connection.snapshots().at("lora_norms");
        CHECK(s.dtype == cr::RunConnection::SnapshotDtype::f32);
        CHECK(s.shape == std::vector<std::int64_t>{2, 2});
        CHECK_FALSE(s.step.has_value());
        CHECK(s.generation == 1);
        CHECK(s.history.empty());
        CHECK_FALSE(s.uniform_history());
    }

    // 2. Stamped heatmap snapshots: same step replaces in-place; distinct steps append.
    send_heatmap({10.0f, 10.0f, 10.0f, 10.0f}, {2, 2}, 10);
    send_heatmap({11.0f, 11.0f, 11.0f, 11.0f}, {2, 2}, 10);  // replaces step 10 in-place
    send_heatmap({20.0f, 20.0f, 20.0f, 20.0f}, {2, 2}, 20);
    send_heatmap({30.0f, 30.0f, 30.0f, 30.0f}, {2, 2}, 30);
    sync_wire(2);
    {
        const auto& s = connection.snapshots().at("lora_norms");
        REQUIRE(s.history.size() == 3);
        CHECK(s.uniform_history());
        CHECK(s.history[0].step == 10);
        float first_val = 0.0f;
        std::memcpy(&first_val, s.history[0].bytes.data(), sizeof(float));
        CHECK(first_val == 11.0f);
        CHECK(s.history[1].step == 20);
        CHECK(s.history[2].step == 30);
        CHECK(connection.snapshot_history_bytes() == 48);
    }

    // 3. Per-view cap (3) drops step 10 when step 40 arrives.
    send_heatmap({40.0f, 40.0f, 40.0f, 40.0f}, {2, 2}, 40);
    sync_wire(3);
    {
        const auto& s = connection.snapshots().at("lora_norms");
        REQUIRE(s.history.size() == 3);
        CHECK(s.history[0].step == 20);
        CHECK(s.history[1].step == 30);
        CHECK(s.history[2].step == 40);
        CHECK(connection.snapshot_history_bytes() == 48);
    }

    // 4. Per-run byte cap (64 bytes): adding two 16-byte image snapshots evicts the globally oldest heatmap entry.
    send_image(std::vector<std::uint8_t>(16, 55), {2, 2, 4}, 25);
    send_image(std::vector<std::uint8_t>(16, 66), {2, 2, 4}, 35);
    sync_wire(4);
    {
        CHECK(connection.snapshot_history_bytes() == 64);
        const auto& hm = connection.snapshots().at("lora_norms");
        const auto& im = connection.snapshots().at("sample");
        REQUIRE(hm.history.size() == 2);
        CHECK(hm.history[0].step == 30);
        CHECK(hm.history[1].step == 40);
        REQUIRE(im.history.size() == 2);
        CHECK(im.history[0].step == 25);
        CHECK(im.history[1].step == 35);
        CHECK(im.uniform_history());
    }

    // 5. Mixed shape inside history makes uniform_history() false while mixed, then true once the old shape ages out.
    send_heatmap({1.0f, 2.0f, 3.0f, 4.0f}, {1, 4}, 50);
    sync_wire(5);
    {
        const auto& hm = connection.snapshots().at("lora_norms");
        CHECK(hm.shape == std::vector<std::int64_t>{1, 4});
        REQUIRE(hm.history.size() == 2);
        CHECK_FALSE(hm.uniform_history());
        CHECK(connection.snapshot_history_bytes() == 64);
    }
    send_heatmap({5.0f, 6.0f, 7.0f, 8.0f}, {1, 4}, 60);
    sync_wire(6);
    {
        const auto& hm = connection.snapshots().at("lora_norms");
        REQUIRE(hm.history.size() == 2);
        CHECK(hm.uniform_history());
        CHECK(hm.history[0].step == 50);
        CHECK(hm.history[1].step == 60);
        CHECK(connection.snapshot_history_bytes() == 64);
    }
    const auto send_series = [&](const std::string& name) {
        const float value = 3.5f;
        wire::Series s;
        s.sub = subs.at(name).sub;
        s.view = name;
        s.total = 1;
        s.stamp_ns = 1000;
        s.values = wire::Section::make("values", CALIPER_NET_DTYPE_F32, {1}, &value, sizeof value);
        send(s);
    };
    for (const auto& name : ordinary) send_series(name);
    sync_wire(8);
    for (const auto& name : ordinary) {
        REQUIRE(connection.series().count(name) == 1);
        CHECK(connection.series().at(name).values == std::vector<float>{3.5f});
    }

    send_views(false);
    sync_wire(9);
    for (const auto& name : probe_columns) REQUIRE(subs.count(name) == 1);
    send_series(probe_columns.front());
    sync_wire(10);
    REQUIRE(connection.series().count(probe_columns.front()) == 1);

    send_views(true);
    send_series(probe_columns.front());  // A sample for the previous subscription can still arrive.
    sync_wire(11);
    CHECK(unsubscribed.size() == probe_columns.size());
    for (const auto& name : probe_columns) {
        CHECK(std::find(unsubscribed.begin(), unsubscribed.end(), subs.at(name).sub) != unsubscribed.end());
        CHECK(connection.series().count(name) == 0);
    }
    for (const auto& name : ordinary) CHECK(connection.series().count(name) == 1);
    connection.close();
}

TEST_CASE("runner: heatmap and image views expose latest, steps, and history across parent and fork") {
    if (std::string(CALIPER_RUNNER_TEST_PYTHON).empty()) {
        MESSAGE("skipped: the build names no Python that imports Caliper LIB");
        return;
    }
    Workspace w("runner_tensor_sources");
    std::ofstream script(w.ws + "/scripts/multi_views.py");
    script << R"PY(import json
import os
import torch
import caliper


def main() -> None:
    run_dir = os.environ["CALIPER_RUN_DIR"]
    link_file = os.environ["CALIPER_RUN_LINK_FILE"]
    params = json.loads(os.environ.get("CALIPER_RUN_PARAMS") or "{}")
    resume = os.environ.get("CALIPER_RUN_RESUME")

    state = {"step": 0, "stop": False}
    tag0 = 1
    if resume:
        with open(resume, encoding="utf-8") as f:
            saved = json.load(f)
        state["step"] = int(saved["step"])
        tag0 = int(saved["params"]["tag"])
    tag = caliper.param("tag", int(params.get("tag", tag0)), min=1, max=100)

    def checkpoint() -> str:
        path = os.path.join(run_dir, f"checkpoint-{state['step']}.json")
        with open(path + ".tmp", "w", encoding="utf-8") as f:
            json.dump({"step": state["step"], "params": {"tag": int(tag.value)}}, f)
        os.replace(path + ".tmp", path)
        return path

    def stop() -> str:
        state["stop"] = True
        return "stopping"

    caliper.action("caliper.checkpoint", checkpoint)
    caliper.action("caliper.stop", stop)
    server = caliper.serve()
    with open(link_file + ".tmp", "w", encoding="utf-8") as f:
        f.write(server._control_url)
    os.replace(link_file + ".tmp", link_file)

    while True:
        state["step"] += 1
        caliper.step(state["step"])
        if state["stop"]:
            caliper.flush()
            raise SystemExit(0)
        t = int(tag.value)
        s = state["step"]
        caliper.series(float(t * 10 + s), name="loss")
        hm = torch.full((4, 4), float(t * 100 + s), dtype=torch.float32)
        caliper.show(hm, name="lora_norms", rate=0)
        px = torch.empty((4, 4, 4), dtype=torch.uint8)
        px[..., 0] = t
        px[..., 1] = s & 0xFF
        px[..., 2] = (s * 3) & 0xFF
        px[..., 3] = 255
        caliper.show(px, name="sample", rate=0)
        caliper.flush()


if __name__ == "__main__":
    main()
)PY";
    script.close();

    cr::ModelRunner::Options o;
    o.workspace = w.ws;
    o.python = w.python;
    cr::ModelRunner runner(o);
    struct Guard {
        cr::ModelRunner& r;
        ~Guard() { r.shutdown(); }
    } guard{runner};

    cb::RunStartRequest start_req;
    start_req.script_path = w.ws + "/scripts/multi_views.py";
    start_req.script = "scripts/multi_views.py";
    start_req.params = json{{"tag", 1}};
    start_req.id = "parent";
    cb::RunEntry parent;
    REQUIRE(!runner.start(start_req, &parent));
    REQUIRE(runner.wait_for(state_is("parent", "running")));

    auto has_steps = [&](const std::string& id, std::uint64_t want) {
        cb::ServedData d = runner.data_source()->read(id, cb::ServedRequest());
        return !d.error && d.tensor.valid() && d.tensor.numel() >= want;
    };
    // Two distinct steps establish the order and the change in the stamped history.
    REQUIRE(runner.wait_for([&](const auto&) {
        return has_steps("run:parent/lora_norms/steps", 2) && has_steps("run:parent/sample/steps", 2);
    }));

    cb::RunForkRequest fork_req;
    fork_req.parent = "parent";
    fork_req.params = json{{"tag", 2}};
    fork_req.id = "child";
    cb::RunEntry child;
    REQUIRE(!runner.fork(fork_req, &child));
    REQUIRE(runner.wait_for(state_is("child", "running")));
    REQUIRE(runner.wait_for([&](const auto&) {
        return has_steps("run:child/lora_norms/steps", 2) && has_steps("run:child/sample/steps", 2);
    }));

    // Verify catalog entries for both parent and fork simultaneously.
    cb::CatalogFilter filter;
    filter.kind = cb::CatalogKind::run;
    const cb::CatalogListResult listed = runner.catalog_provider()->list(filter);
    std::map<std::string, cb::CatalogEntry> by_id;
    for (const cb::CatalogEntry& e : listed.entries) {
        REQUIRE_MESSAGE(cb::validate_catalog_entry(e).ok(), e.id);
        by_id[e.id] = e;
    }
    for (const std::string& run_id : {std::string("parent"), std::string("child")}) {
        REQUIRE(by_id.count("run:" + run_id + "/loss") == 1);
        CHECK(by_id.at("run:" + run_id + "/loss").origin.view_type == "series");

        REQUIRE(by_id.count("run:" + run_id + "/lora_norms") == 1);
        const auto& hm_e = by_id.at("run:" + run_id + "/lora_norms");
        CHECK(hm_e.origin.view_type == "heatmap");
        CHECK(hm_e.dtype == cb::CatalogDtype::f32);
        CHECK(hm_e.shape == std::vector<std::int64_t>{4, 4});

        REQUIRE(by_id.count("run:" + run_id + "/lora_norms/steps") == 1);
        const auto& hm_steps_e = by_id.at("run:" + run_id + "/lora_norms/steps");
        CHECK(hm_steps_e.dtype == cb::CatalogDtype::f32);
        REQUIRE(hm_steps_e.shape);
        CHECK(hm_steps_e.shape->size() == 1);

        REQUIRE(by_id.count("run:" + run_id + "/lora_norms/history") == 1);
        const auto& hm_hist_e = by_id.at("run:" + run_id + "/lora_norms/history");
        CHECK(hm_hist_e.dtype == cb::CatalogDtype::f32);
        REQUIRE(hm_hist_e.shape);
        REQUIRE(hm_hist_e.shape->size() == 3);
        CHECK((*hm_hist_e.shape)[1] == 4);
        CHECK((*hm_hist_e.shape)[2] == 4);

        REQUIRE(by_id.count("run:" + run_id + "/sample") == 1);
        const auto& im_e = by_id.at("run:" + run_id + "/sample");
        CHECK(im_e.origin.view_type == "image");
        CHECK(im_e.dtype == cb::CatalogDtype::u8);
        CHECK(im_e.shape == std::vector<std::int64_t>{4, 4, 4});

        REQUIRE(by_id.count("run:" + run_id + "/sample/steps") == 1);
        REQUIRE(by_id.count("run:" + run_id + "/sample/history") == 1);
        const auto& im_hist_e = by_id.at("run:" + run_id + "/sample/history");
        CHECK(im_hist_e.dtype == cb::CatalogDtype::u8);
        REQUIRE(im_hist_e.shape);
        REQUIRE(im_hist_e.shape->size() == 4);
        CHECK((*im_hist_e.shape)[1] == 4);
        CHECK((*im_hist_e.shape)[2] == 4);
        CHECK((*im_hist_e.shape)[3] == 4);
    }

    auto verify_run_views = [&](const std::string& run_id, int tag) {
        auto ds = runner.data_source();
        auto cp = runner.catalog_provider();

        // Heatmap latest, steps, and history.
        CHECK(ds->generation("run:" + run_id + "/lora_norms") > 0);
        CHECK(ds->generation("run:" + run_id + "/lora_norms/steps") > 0);
        CHECK(ds->generation("run:" + run_id + "/lora_norms/history") > 0);
        const cb::ServedData hm_latest = ds->read("run:" + run_id + "/lora_norms", cb::ServedRequest());
        REQUIRE(!hm_latest.error);
        CHECK(hm_latest.tensor.dtype() == cb::DType::f32);
        CHECK(hm_latest.tensor.shape() == std::vector<std::int64_t>{4, 4});
        CHECK(hm_latest.generation > 0);

        const cb::ServedData hm_steps = ds->read("run:" + run_id + "/lora_norms/steps", cb::ServedRequest());
        const cb::ServedData hm_hist = ds->read("run:" + run_id + "/lora_norms/history", cb::ServedRequest());
        REQUIRE(!hm_steps.error);
        REQUIRE(!hm_hist.error);
        CHECK(hm_steps.tensor.dtype() == cb::DType::f32);
        CHECK(hm_hist.tensor.dtype() == cb::DType::f32);
        const std::uint64_t k_hm = std::min<std::uint64_t>(hm_steps.tensor.numel(),
                                                           static_cast<std::uint64_t>(hm_hist.tensor.shape().at(0)));
        REQUIRE(k_hm >= 2);
        for (std::uint64_t k = 0; k < k_hm; ++k) {
            const float step_v = static_cast<float>(hm_steps.tensor.element(k));
            if (k > 0) CHECK(step_v > static_cast<float>(hm_steps.tensor.element(k - 1)));
            const float expected = static_cast<float>(tag * 100) + step_v;
            CHECK(static_cast<float>(hm_hist.tensor.element(k * 16)) == expected);
            CHECK(static_cast<float>(hm_hist.tensor.element(k * 16 + 15)) == expected);
        }

        // Image latest, steps, and history.
        CHECK(ds->generation("run:" + run_id + "/sample") > 0);
        CHECK(ds->generation("run:" + run_id + "/sample/steps") > 0);
        CHECK(ds->generation("run:" + run_id + "/sample/history") > 0);
        const cb::ServedData im_latest = ds->read("run:" + run_id + "/sample", cb::ServedRequest());
        REQUIRE(!im_latest.error);
        CHECK(im_latest.tensor.dtype() == cb::DType::u8);
        CHECK(im_latest.tensor.shape() == std::vector<std::int64_t>{4, 4, 4});
        CHECK(im_latest.tensor.data()[0] == static_cast<std::uint8_t>(tag));
        CHECK(im_latest.tensor.data()[3] == 255);

        const cb::ServedData im_steps = ds->read("run:" + run_id + "/sample/steps", cb::ServedRequest());
        const cb::ServedData im_hist = ds->read("run:" + run_id + "/sample/history", cb::ServedRequest());
        REQUIRE(!im_steps.error);
        REQUIRE(!im_hist.error);
        CHECK(im_steps.tensor.dtype() == cb::DType::f32);
        CHECK(im_hist.tensor.dtype() == cb::DType::u8);
        const std::uint64_t k_im = std::min<std::uint64_t>(im_steps.tensor.numel(),
                                                           static_cast<std::uint64_t>(im_hist.tensor.shape().at(0)));
        REQUIRE(k_im >= 2);
        for (std::uint64_t k = 0; k < k_im; ++k) {
            const int step_i = static_cast<int>(im_steps.tensor.element(k));
            if (k > 0) CHECK(step_i > static_cast<int>(im_steps.tensor.element(k - 1)));
            const std::uint8_t* frame = im_hist.tensor.data() + k * 64;
            CHECK(frame[0] == static_cast<std::uint8_t>(tag));
            CHECK(frame[1] == static_cast<std::uint8_t>(step_i & 0xFF));
            CHECK(frame[2] == static_cast<std::uint8_t>((step_i * 3) & 0xFF));
            CHECK(frame[3] == 255);
        }

        // Catalog sample() and max_bytes enforcement.
        const cb::CatalogSampleResult s_im = cp->sample("run:" + run_id + "/sample", cb::CatalogSampleRequest());
        REQUIRE(!s_im.error);
        CHECK(s_im.sample.dtype == cb::CatalogDtype::u8);
        CHECK(s_im.sample.shape == std::vector<std::int64_t>{4, 4, 4});

        const cb::CatalogSampleResult s_hist = cp->sample("run:" + run_id + "/sample/history", cb::CatalogSampleRequest());
        REQUIRE(!s_hist.error);
        CHECK(s_hist.sample.dtype == cb::CatalogDtype::u8);
        REQUIRE(s_hist.sample.shape);
        CHECK(s_hist.sample.shape->size() == 4);

        cb::ServedRequest tiny;
        tiny.max_bytes = 1;
        CHECK(ds->read("run:" + run_id + "/sample", tiny).error.code == caliper_codes::kResolveTooLarge);
        CHECK(ds->read("run:" + run_id + "/sample/history", tiny).error.code == caliper_codes::kResolveTooLarge);
    };

    verify_run_views("parent", 1);
    verify_run_views("child", 2);

    // Stop both runs cleanly and verify snapshot sources remain readable afterward.
    cb::RunEntry stopped;
    REQUIRE(!runner.stop("parent", 30, &stopped));
    REQUIRE(!runner.stop("child", 30, &stopped));
    REQUIRE(runner.wait_for(state_is("parent", "exited")));
    REQUIRE(runner.wait_for(state_is("child", "exited")));
    CHECK(runner.running_pids().empty());

    verify_run_views("parent", 1);
    verify_run_views("child", 2);
}

TEST_CASE("runner: a shipped start takes the interpreter and the import path from the app, not the workspace") {
    Workspace w("shipped-start");
    struct Environment {
        std::optional<std::string> old;
        Environment() {
            if (const char* value = std::getenv(caliper_env::kRunPython)) old = value;
            unsetenv(caliper_env::kRunPython);
        }
        ~Environment() {
            if (old) setenv(caliper_env::kRunPython, old->c_str(), 1);
        }
    } environment;
    // The interpreter: a workspace .venv is used for an ordinary start and skipped for a shipped one.
    fs::create_directories(w.ws + "/.venv/bin");
    std::ofstream(w.ws + "/.venv/bin/python") << "";
    cr::ModelRunner::Options options;
    options.workspace = w.ws;
    std::string error;
    CHECK(cr::runner_python(options, &error, false) == w.ws + "/.venv/bin/python");
    CHECK(cr::runner_python(options, &error, true) != w.ws + "/.venv/bin/python");
    options.python = w.python;
    CHECK(cr::runner_python(options, &error, true) == w.python);

    // The import path: a module beside the script is found by an ordinary start and not by a shipped one.
    std::ofstream(w.ws + "/shadowmod.py") << "";
    std::ofstream(w.ws + "/path_probe.py")
        << "import importlib.util, json, sys\n"
           "print(json.dumps({'found': importlib.util.find_spec('shadowmod') is not None,\n"
           "                  'safe_path': bool(sys.flags.safe_path)}))\n";
    cr::ModelRunner runner(options);
    struct Guard { cr::ModelRunner& runner; ~Guard() { runner.shutdown(); } } guard{runner};
    for (const bool shipped : {false, true}) {
        cb::RunStartRequest request;
        request.script = "path_probe.py";
        request.script_path = w.ws + "/path_probe.py";
        request.id = shipped ? "probe-shipped" : "probe-ordinary";
        request.shipped = shipped;
        cb::RunEntry entry;
        REQUIRE(!runner.start(request, &entry));
        REQUIRE(runner.wait_for(state_is(entry.id, "exited")));
        const auto seen = json::parse(read_file(w.ws + "/runs/" + entry.id + "/output.log"));
        CHECK(seen.at("found") == !shipped);
        CHECK(seen.at("safe_path") == shipped);
    }
    CHECK(runner.running_pids().empty());
}

TEST_CASE("runner: a shipped start is refused after the script or the interpreter of its card changed") {
    Workspace w("shipped-review");
    const std::string marker = w.ws + "/marker.txt";
    const std::string python = w.ws + "/interpreter";
    const auto program = [&](const std::string& path, const std::string& text) {
        std::ofstream(path + ".new") << text;
        fs::permissions(path + ".new", fs::perms::owner_all);
        fs::rename(path + ".new", path);
    };
    program(python, "#!/bin/sh\necho started > '" + marker + "'\n");
    cr::ModelRunner::Options options;
    options.workspace = w.ws;
    options.python = python;
    cr::ModelRunner runner(options);
    struct Guard { cr::ModelRunner& runner; ~Guard() { runner.shutdown(); } } guard{runner};
    cb::RunStartRequest request = w.start({});
    request.shipped = true;
    request.reviewed_interpreter = runner.interpreter(true);
    REQUIRE(request.reviewed_interpreter->path == python);
    cb::RunEntry entry;
    const auto review = [&](const char* id) {
        request.id = id;
        request.reviewed_identity = cb::run_start_identity(python, request.script_path);
        REQUIRE_FALSE(request.reviewed_identity.empty());
    };
    const auto refused = [&] {
        CHECK(runner.start(request, &entry).code == caliper_codes::kHistoryConflict);
        CHECK_FALSE(fs::exists(w.ws + "/runs/" + request.id));
        CHECK_FALSE(fs::exists(marker));
    };

    review("same");
    REQUIRE(!runner.start(request, &entry));
    REQUIRE(runner.wait_for(state_is(entry.id, "exited")));
    CHECK(fs::exists(marker));
    fs::remove(marker);

    review("changed-script");
    std::ofstream(request.script_path) << "print('another program')\n";
    refused();
    review("changed-interpreter");
    program(python, "#!/bin/sh\necho another > '" + marker + "'\n");
    refused();
}

TEST_CASE("runner: the interpreter that a card names is the one that the start runs") {
    Workspace w("interpreter-line");
    struct Environment {
        std::optional<std::string> old;
        Environment() {
            if (const char* value = std::getenv(caliper_env::kRunPython)) old = value;
            unsetenv(caliper_env::kRunPython);
        }
        ~Environment() {
            if (old) setenv(caliper_env::kRunPython, old->c_str(), 1);
        }
    } environment;
    // A workspace .venv whose interpreter writes its own name into a marker file and ends.
    fs::create_directories(w.ws + "/.venv/bin");
    const std::string venv_python = w.ws + "/.venv/bin/python";
    const std::string marker = w.ws + "/marker.txt";
    const std::string target = w.ws + "/interpreter";
    std::ofstream(target) << "#!/bin/sh\necho \"$0\" > '" << marker << "'\n";
    fs::permissions(target, fs::perms::owner_all);
    fs::create_symlink(target, venv_python);

    cr::ModelRunner::Options options;
    options.workspace = w.ws;
    std::string error;
    const cb::RunInterpreter chosen = cr::runner_interpreter(options, &error, false);
    CHECK(chosen.path == venv_python);
    CHECK(chosen.source == "workspace");

    {
        cr::ModelRunner runner(options);
        struct Guard { cr::ModelRunner& runner; ~Guard() { runner.shutdown(); } } guard{runner};
        CHECK(runner.interpreter(false).path == chosen.path);   // the runner's own answer is the same choice
        cb::RunStartRequest request = w.start({});
        request.id = "named";
        request.reviewed_interpreter = chosen;
        request.reviewed_identity = cb::run_start_identity(chosen.path, request.script_path);
        REQUIRE_FALSE(request.reviewed_identity.empty());
        cb::RunEntry entry;
        REQUIRE(!runner.start(request, &entry));
        REQUIRE(runner.wait_for(state_is(entry.id, "exited")));
        CHECK(read_file(marker) == venv_python + "\n");

        // Another program at the path of the script. The existing review cannot start it.
        std::ofstream(request.script_path) << "print('another program')\n";
        fs::remove(marker);
        request.id = "changed-script";
        CHECK(runner.start(request, &entry).code == caliper_codes::kHistoryConflict);
        CHECK_FALSE(fs::exists(w.ws + "/runs/changed-script"));
        CHECK_FALSE(fs::exists(marker));

        // Replace the interpreter file at the same path. The review of the new script cannot start it.
        request.reviewed_identity = cb::run_start_identity(chosen.path, request.script_path);
        const std::string updated = w.ws + "/updated-interpreter";
        std::ofstream(updated) << "#!/bin/sh\nexit 0\n";
        fs::permissions(updated, fs::perms::owner_all);
        fs::rename(updated, target);
        request.id = "changed";
        CHECK(runner.start(request, &entry).code == caliper_codes::kHistoryConflict);
        CHECK_FALSE(fs::exists(w.ws + "/runs/changed"));
    }
    // An existing but unusable workspace entry still takes precedence over fallback Python.
    fs::remove(venv_python);
    fs::create_directory(venv_python);
    CHECK(cr::runner_python(options, &error) == venv_python);
    {
        cr::ModelRunner runner(options);
        struct Guard { cr::ModelRunner& runner; ~Guard() { runner.shutdown(); } } guard{runner};
        cb::RunEntry entry;
        CHECK(runner.start(w.start({}), &entry).code == cb::kRunStartFailed);
        CHECK(runner.list().empty());
    }
    fs::remove(venv_python);
    fs::create_symlink(target, venv_python);
    // The other configured sources: environment, option, and demo.
    setenv(caliper_env::kRunPython, venv_python.c_str(), 1);
    CHECK(cr::runner_interpreter(options, &error, false).source == "environment");
    options.python = venv_python;
    CHECK(cr::runner_interpreter(options, &error, false).source == "option");
    options.python_source = "demo";
    CHECK(cr::runner_interpreter(options, &error, false).source == "demo");
    options.python_source.clear();
    // A shipped start skips the workspace choice, so the card for it would not name the .venv.
    options.python.clear();
    unsetenv(caliper_env::kRunPython);
    CHECK(cr::runner_interpreter(options, &error, true).source != "workspace");

    // Managed and PATH fallback sources (tested deterministically via set_app_data_dir_override and PATH).
    struct DataAndPathGuard {
        std::optional<std::string> old_path;
        fs::path cwd = fs::current_path();
        DataAndPathGuard() {
            if (const char* v = std::getenv("PATH")) old_path = v;
        }
        ~DataAndPathGuard() {
            std::error_code ec;
            fs::current_path(cwd, ec);
            caliper::set_app_data_dir_override("");
            if (old_path) setenv("PATH", old_path->c_str(), 1);
            else unsetenv("PATH");
        }
    } data_path_guard;

    const std::string managed_data = w.ws + "/managed-data";
    fs::create_directories(managed_data + "/venv/bin");
    const std::string managed_py = managed_data + "/venv/bin/python";
    std::ofstream(managed_py) << "#!/bin/sh\nexit 0\n";
    fs::permissions(managed_py, fs::perms::owner_all);
    caliper::set_app_data_dir_override(managed_data);
    {
        const cb::RunInterpreter managed = cr::runner_interpreter(options, &error, true);
        CHECK(managed.path == managed_py);
        CHECK(managed.source == "managed");
    }

    const std::string empty_data = w.ws + "/empty-data";
    const std::string fake_path_bin = w.ws + "/fake-path-bin";
    fs::create_directories(empty_data);
    fs::create_directories(fake_path_bin);
    const std::string path_py = fake_path_bin + "/python3";
    std::ofstream(path_py) << "#!/bin/sh\nexit 0\n";
    fs::permissions(path_py, fs::perms::owner_all);
    caliper::set_app_data_dir_override(empty_data);
    setenv("PATH", fake_path_bin.c_str(), 1);
    {
        const cb::RunInterpreter from_path = cr::runner_interpreter(options, &error, true);
        CHECK(from_path.path == path_py);
        CHECK(from_path.source == "path");
    }

    fs::current_path(w.ws);
    caliper::set_app_data_dir_override("managed-data");
    const cb::RunInterpreter relative_managed = cr::runner_interpreter(options, &error, true);
    CHECK(relative_managed.path == managed_py);
    CHECK(relative_managed.source == "managed");

    caliper::set_app_data_dir_override(empty_data);
    fs::create_symlink(path_py, "python3");
    setenv("PATH", ".", 1);
    const cb::RunInterpreter relative_path = cr::runner_interpreter(options, &error, true);
    CHECK(relative_path.path.empty());
    CHECK(error.find("python3 was not found on PATH") != std::string::npos);
}

TEST_CASE("runner: RunConnection retains intervention points across compact CONTROLS and resets on session change") {
    namespace wire = caliper_net::wire;
    caliper_net::Server server;
    std::string why;
    REQUIRE(server.listen(0, &why));
    cr::RunConnection connection;
    REQUIRE(connection.open("ws://127.0.0.1:" + std::to_string(server.port()) +
        "/v3/stream?token=runner_compact_0123456789", &why));
    caliper_net::ConnId peer = 0;
    const auto send = [&](const wire::Message& message) {
        std::vector<std::uint8_t> bytes;
        REQUIRE(wire::encode(message, &bytes, nullptr, CALIPER_NET_MINOR_3_2));
        REQUIRE(server.send(peer, bytes.data(), bytes.size()));
    };
    const auto pump = [&] {
        connection.poll(0);
        for (auto& event : server.poll(0)) {
            if (event.type == caliper_net::Event::Type::Request) REQUIRE(server.accept(event.conn));
            if (event.type != caliper_net::Event::Type::Message) continue;
            peer = event.conn;
            wire::Message message;
            REQUIRE(wire::decode(event.data.data(), event.data.size(), &message).ok());
            if (std::holds_alternative<wire::Hello>(message)) {
                wire::Welcome welcome;
                welcome.role = CALIPER_NET_ROLE_PRODUCER;
                welcome.session = wire::Identity{"session-a", "fixture.py", 1, 1}.to_json();
                welcome.capabilities = {CALIPER_NET_CAP_CONTROLS, CALIPER_NET_CAP_INTERVENTIONS};
                welcome.control = true;
                send(welcome);
                wire::Views views;
                views.session = "session-a";
                views.views = caliper_net::Json::array();
                send(views);
            }
        }
        connection.poll(0);
    };
    const auto until = [&](const std::function<bool()>& ready) {
        while (!ready()) pump();
    };
    until([&] { return connection.session() == "session-a"; });

    auto pt = [](const char* name) {
        caliper_net::Json p = caliper_net::Json::object();
        p.set("point", name);
        p.set("module", name);
        p.set("kind", "module");
        return p;
    };

    wire::Controls full;
    full.run = caliper_net::Json::object();
    full.run.set("state", CALIPER_NET_RUN_RUNNING);
    full.run.set("step", std::uint64_t(1));
    full.interventions = caliper_net::Json::object();
    caliper_net::Json pts = caliper_net::Json::array();
    pts.push(pt("conv1"));
    pts.push(pt("fc1"));
    full.interventions.set("points", pts);
    full.interventions.set("active", caliper_net::Json::array());
    send(full);
    until([&] { return connection.controls().is_object() && connection.controls()["run"].value("step", 0) == 1; });
    REQUIRE(connection.controls()["interventions"]["points"].size() == 2);

    // Compact CONTROLS without points keeps the 2 points while updating step and active.
    wire::Controls compact;
    compact.run = caliper_net::Json::object();
    compact.run.set("state", CALIPER_NET_RUN_RUNNING);
    compact.run.set("step", std::uint64_t(2));
    compact.interventions = caliper_net::Json::object();
    caliper_net::Json act = caliper_net::Json::array();
    caliper_net::Json entry = caliper_net::Json::object();
    entry.set("point", "conv1");
    entry.set("op", "ablate");
    entry.set("state", "active");
    entry.set("since_step", std::uint64_t(2));
    act.push(entry);
    compact.interventions.set("active", act);
    send(compact);
    until([&] { return connection.controls()["run"].value("step", 0) == 2; });
    REQUIRE(connection.controls()["interventions"]["points"].size() == 2);
    CHECK(connection.controls()["interventions"]["points"][0]["point"] == "conv1");
    CHECK(connection.controls()["interventions"]["active"].size() == 1);

    // Explicit empty points clears points.
    wire::Controls cleared = compact;
    cleared.run.set("step", std::uint64_t(3));
    cleared.interventions.set("points", caliper_net::Json::array());
    send(cleared);
    until([&] { return connection.controls()["run"].value("step", 0) == 3; });
    CHECK(connection.controls()["interventions"]["points"].empty());

    // Restore points, then switch session via VIEWS: compact CONTROLS in new session gets empty points.
    full.run.set("step", std::uint64_t(4));
    send(full);
    until([&] { return connection.controls()["run"].value("step", 0) == 4; });
    REQUIRE(connection.controls()["interventions"]["points"].size() == 2);

    wire::Views next_views;
    next_views.session = "session-b";
    next_views.views = caliper_net::Json::array();
    send(next_views);
    compact.run.set("step", std::uint64_t(1));
    send(compact);
    until([&] { return connection.session() == "session-b" && connection.controls().is_object() &&
                       connection.controls()["run"].value("step", 0) == 1; });
    CHECK(connection.controls()["interventions"]["points"].empty());
    connection.close();
}
