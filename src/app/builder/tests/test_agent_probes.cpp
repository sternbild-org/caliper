// The probes of the inline chat settings: the loopback check of a local Ollama server and its offer, List and Probe
// through caliper-agent against a fake model server on loopback, the environment, the late answer, the time limit on a
// silent child, and the end of the child with the settings.
#include "app/builder/agent_settings.h"
#include "app/builder/tests/fake_model_server.h"
#include "core/jobs/progress_watchdog.h"
#include "support/agent_settings_fixture.h"
#include "support/platform/test_proc_posix.h"
#include "support/scoped_env.h"
#include "support/test_wait.h"

#include <agent/sidecar/key_store.h>
#include <core/error.h>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <sys/stat.h>
#include <sys/types.h>

using namespace caliper_host;
using namespace settings_test;
namespace agent = caliper_builder::agent;
using nlohmann::json;

namespace {

// Waits on the settings' state until no probe runs, then takes its answer. The
// deadline is sized for a slow runner; a probe still running after it fails
// the test here instead of letting it go on with no answer.
void settle(AgentSettings& s) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(caliper_test::scaled_wait(150));
    while (s.busy() && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    REQUIRE_MESSAGE(!s.busy(), "the probe did not answer within 150 s");
    s.frame();
}

// A store that has a key but cannot read it, as a locked keychain.
class LockedKeyStore final : public agent::KeyStore {
protected:
    caliper_builder::Error do_set(const std::string&, const std::string&) override { return {}; }
    agent::KeyPresence do_has(const std::string&) override { return {{}, true}; }
    caliper_builder::Error do_remove(const std::string&) override { return {}; }
    caliper_builder::Error do_read(const std::string&, std::string*) override {
        return {"keystore.failed", "The store is locked."};
    }
};

// A stand-in for caliper-agent's probe: a package caliper.agent under
// `source`/python that writes its process id to FAKE_PROBE_PID_FILE, waits
// for SIGTERM, or reads the answer when the test opens the gate.
void write_fake_probe(const std::string& source) {
    const fs::path caliper_pkg = fs::path(source) / "sdk" / "python" / "caliper";
    const fs::path pkg = caliper_pkg / "agent";
    fs::create_directories(pkg);
    std::ofstream(caliper_pkg / "__init__.py") << "";
    std::ofstream(pkg / "__init__.py") << "";
    std::ofstream(pkg / "__main__.py") << R"(import os, time
pid_file = os.environ.get("FAKE_PROBE_PID_FILE", "")
if pid_file:
    import signal
    def stop(*_):
        with open(pid_file + ".end", "w") as out:
            out.write("stopped")
        raise SystemExit(0)
    signal.signal(signal.SIGTERM, stop)
    with open(pid_file, "w") as out:
        out.write(f"{os.getpid()}\n")
    signal.pause()
gate = os.environ.get("FAKE_PROBE_GATE", "")
deadline = time.monotonic() + 600
while gate and not os.path.exists(gate) and time.monotonic() < deadline:
    time.sleep(0.02)
print(os.environ.get("FAKE_PROBE_ANSWER", "{}"), flush=True)
)";
}

// The interpreter for a test that runs write_fake_probe()'s package. The probe runs as `python -P -m caliper.agent`
// with PYTHONPATH set to the fake, but a test Python with an editable install of caliper (a worktree's venv) has an
// import hook in its site packages that comes before PYTHONPATH, thus the real probe would run and the fake would
// not. A wrapper that adds -S starts the interpreter without the site packages, so no hook loads and the fake wins
// whatever the test Python has installed. The fake needs only the standard library.
std::string fake_probe_python(const std::string& dir, const std::string& python) {
    const fs::path wrapper = fs::path(dir) / "python-without-site";
    write_executable_script(wrapper, "#!/bin/sh\nexec '" + python + "' -S \"$@\"\n");
    return wrapper.string();
}

}  // namespace

TEST_SUITE_BEGIN("settings");

TEST_CASE("agent settings: probe_local_ollama enforces loopback-only addresses without network calls") {
    for (const std::string& bad : {"", "http://example.com:11434/v1", "https://localhost:11434/v1",
                                   "http://user:pass@127.0.0.1:11434/v1", "http://192.168.1.5:11434/v1",
                                   "http://10.0.0.1:11434", "ftp://127.0.0.1:11434"}) {
        CAPTURE(bad);
        const LocalOllamaOffer offer = probe_local_ollama(bad, 200);
        CHECK_FALSE(offer.detected);
        CHECK(offer.models.empty());
        CHECK(offer.model.empty());
    }
    // Loopback port with nothing listening fails cleanly within the short timeout.
    const LocalOllamaOffer none = probe_local_ollama("http://127.0.0.1:9/v1", 200);
    CHECK_FALSE(none.detected);
    CHECK(none.models.empty());
}

TEST_CASE("agent settings: probe timeout defaults to the progress watchdog silence limit") {
    const caliper_test::ScopedEnv probe_silence("CALIPER_PROBE_SILENCE_MS", nullptr);
    const caliper_test::ScopedEnv watchdog_silence("CALIPER_WATCHDOG_SILENCE_MS", nullptr);
    {
        AgentSettings::Options o;
        CHECK(o.probe_timeout_ms == static_cast<int>(kDefaultSilenceMs));
    }
    watchdog_silence.set("45000");
    {
        AgentSettings::Options o;
        CHECK(o.probe_timeout_ms == 45000);
    }
    probe_silence.set("12s");
    {
        AgentSettings::Options o;
        CHECK(o.probe_timeout_ms == 12000);
    }
}

TEST_SUITE_END();

TEST_SUITE_BEGIN("agent");

TEST_CASE("agent settings: List and Probe through caliper-agent on a fake local server") {
    const std::string python = CALIPER_BUILDER_TEST_PYTHON;
    if (python.empty()) {
        MESSAGE("caliper_agent_settings_agent skipped: no CALIPER_BUILDER_TEST_PYTHON");
        return;
    }
    const std::string agent_dir = std::string(CALIPER_TEST_SOURCE_ROOT) + "/src/agent/sidecar";
    std::string why;
    auto server = test::FakeModelServer::start(
        python, agent_dir, {"--models", "local-a,local-b", "--context", "65536", "--ollama-show"}, &why);
    REQUIRE_MESSAGE(server, why);
    const std::string dir = tmp_dir("probe");
    agent::MemoryKeyStore keys;
    AgentSettings s;
    AgentSettings::Options o = options_in(dir, &keys);
    o.now = {};
    o.python = python;
    o.source = CALIPER_REPO_ROOT;
    o.probe_env = {{"CALIPER_AGENT_OFFLINE", "1"}};
    s.start(o);
    s.choose_preset("ollama");
    s.set_base_url(server->base_url());
    s.list_models();
    settle(s);
    CHECK(s.model_choices() == std::vector<std::string>{"local-a", "local-b"});
    s.set_model("local-b");
    s.probe(true);
    settle(s);
    AgentCapabilities c = s.capabilities();
    CHECK(c.tools == std::optional<bool>(true));
    CHECK(c.tools_source == "probe");
    CHECK(c.vision == std::optional<bool>(true));
    // The Ollama preset loads the model with its own context length, not the
    // 65,536 the server lists, and the probe read the cache a token takes.
    CHECK(c.context == std::optional<long long>(32768));
    CHECK(c.context_source == "preset");
    CHECK(c.kv_bytes_per_token == std::optional<long long>(17 * 4 * 512 * 2));
    CHECK(s.state().empty());
    CHECK(s.cache_note().empty());   // 32,768 tokens: about 2.3 GB
    // The person raises the context length: the note says what it costs.
    s.set_override("context_length", "262144");
    settle(s);
    CHECK(s.capabilities().context == std::optional<long long>(262144));
    CHECK(s.cache_note() == "Context cache about 18 GB");
    s.set_override("context_length", "auto");
    settle(s);
    CHECK(s.cache_note().empty());
    // The person's override, kept in the probe's cache, which the app's agent reads too.
    s.set_override("tools", "no");
    settle(s);
    CHECK(s.state() == "No tool calling");
    const double now =
        (double)std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    CHECK(agent_launch(s.data(), &keys, dir, now).why == "No tool calling");
    s.set_override("tools", "auto");
    settle(s);
    CHECK(s.state().empty());
    // A server that refuses tools.
    auto no_tools = test::FakeModelServer::start(python, agent_dir, {"--models", "text-only", "--refuse-tools"}, &why);
    REQUIRE_MESSAGE(no_tools, why);
    s.set_base_url(no_tools->base_url());
    s.set_model("text-only");
    s.probe(true);
    settle(s);
    CHECK(s.capabilities().tools == std::optional<bool>(false));
    CHECK(s.state() == "No tool calling");
    const std::string cache = read_text((fs::path(dir) / "model-capabilities.json").string());
    CHECK(cache.find("sk-") == std::string::npos);
}

TEST_CASE("agent settings: the probe never passes on a key or an endpoint from the app's own environment") {
    const std::string python = CALIPER_BUILDER_TEST_PYTHON;
    if (python.empty()) {
        MESSAGE("caliper_agent_settings_agent skipped: no CALIPER_BUILDER_TEST_PYTHON");
        return;
    }
    const std::string agent_dir = std::string(CALIPER_TEST_SOURCE_ROOT) + "/src/agent/sidecar";
    const std::string dir = tmp_dir("probe-env");
    const std::string record = dir + "/requests.jsonl";
    std::string why;
    auto server = test::FakeModelServer::start(python, agent_dir, {"--models", "local-a", "--record", record}, &why);
    REQUIRE_MESSAGE(server, why);
    // The app's own environment holds keys and endpoints of its own; none may
    // reach the server the person chose.
    const std::string inherited = "sk-TESTONLY-inherited-0123456789abcdef";
    const caliper_test::ScopedEnv model_key("CALIPER_MODEL_API_KEY", inherited.c_str());
    const caliper_test::ScopedEnv anthropic_key("ANTHROPIC_API_KEY", inherited.c_str());
    const caliper_test::ScopedEnv openai_key("OPENAI_API_KEY", inherited.c_str());
    const caliper_test::ScopedEnv openai_address("OPENAI_BASE_URL", "http://127.0.0.1:9/v1");
    const caliper_test::ScopedEnv anthropic_address("ANTHROPIC_BASE_URL", "http://127.0.0.1:9");
    const caliper_test::ScopedEnv offline("CALIPER_AGENT_OFFLINE", "1");
    auto requests = [&] {
        std::vector<json> out;
        std::istringstream lines(read_text(record));
        for (std::string line; std::getline(lines, line);)
            if (!line.empty()) out.push_back(json::parse(line));
        return out;
    };
    auto options = [&](const std::string& name, agent::KeyStore* keys) {
        AgentSettings::Options o = options_in(tmp_dir("probe-env-" + name), keys);
        o.now = {};
        o.python = python;
        o.source = CALIPER_REPO_ROOT;
        o.probe_env = {{"CALIPER_AGENT_OFFLINE", "1"}};
        return o;
    };

    // A store that holds the Custom entry's key but cannot read it: the probe
    // does not run, as the sidecar's start would not, and nothing reaches the
    // server.
    {
        LockedKeyStore locked;
        AgentSettings s;
        s.start(options("locked", &locked));
        s.choose_preset("custom");
        s.set_base_url(server->base_url());
        s.set_model("local-a");
        s.probe(true);
        settle(s);
        CHECK(s.probe_answer().failure == "Unreadable key");
        CHECK_FALSE(s.probe_answer().ran);
        CHECK(requests().empty());
    }
    // No store at all, and a Custom entry, whose key is optional: the server
    // is still listed and probed, with no key from the environment.
    {
        AgentSettings s;
        s.start(options("no-store", nullptr));
        s.choose_preset("custom");
        s.set_base_url(server->base_url());
        s.list_models();
        settle(s);
        CHECK(s.model_choices() == std::vector<std::string>{"local-a"});
        s.set_model("local-a");
        s.probe(true);
        settle(s);
        CHECK(s.probe_answer().ran);
        CHECK(s.capabilities().tools == std::optional<bool>(true));
    }
    // A local server through the store, which needs no key: probed, no key.
    {
        agent::MemoryKeyStore keys;
        AgentSettings s;
        s.start(options("local", &keys));
        s.choose_preset("lmstudio");
        s.set_base_url(server->base_url());
        s.set_model("local-a");
        s.probe(true);
        settle(s);
        CHECK(s.probe_answer().ran);
    }
    const std::vector<json> seen = requests();
    // At least the list, then a model list and a test call from each of the two probes.
    CHECK(seen.size() >= 1 + 2 * 2);
    for (const json& r : seen) {
        CAPTURE(r.dump());
        const std::string auth = r["authorization"].is_string() ? r["authorization"].get<std::string>() : std::string();
        CHECK(auth.find(inherited) == std::string::npos);
        CHECK(auth.find("TESTONLY") == std::string::npos);
    }
    // A provider that requires a key, with none stored: refused at once,
    // before any child starts, as the sidecar's start refuses.
    {
        agent::MemoryKeyStore keys;
        AgentSettings s;
        s.start(options("required", &keys));
        s.choose_preset("openai");
        s.set_model("gpt-test");
        s.probe(true);
        CHECK_FALSE(s.busy());
        CHECK(s.probe_answer().failure == "No key");
        AgentSettings none;
        none.start(options("required-no-store", nullptr));
        none.choose_preset("gemini");
        none.set_model("gemini-test");
        none.probe(true);
        CHECK_FALSE(none.busy());
        CHECK(none.probe_answer().failure == "No key");
    }
}

TEST_CASE("agent settings: the probe's child ends when the app shuts the settings down or they go") {
    const std::string python = CALIPER_BUILDER_TEST_PYTHON;
    if (python.empty()) {
        MESSAGE("caliper_agent_settings_agent skipped: no CALIPER_BUILDER_TEST_PYTHON");
        return;
    }
    const std::string dir = tmp_dir("probe-quit");
    write_fake_probe(dir + "/src");
    agent::MemoryKeyStore keys;
    for (const bool destroy : {false, true}) {
        CAPTURE(destroy);
        const std::string pid_file = dir + (destroy ? "/destroy.pid" : "/shutdown.pid");
        auto s = std::make_unique<AgentSettings>();
        AgentSettings::Options o = options_in(dir, &keys);
        o.python = fake_probe_python(dir, python);
        o.source = dir + "/src";
        REQUIRE(::mkfifo(pid_file.c_str(), 0600) == 0);
        o.probe_env = {{"CALIPER_AGENT_OFFLINE", "1"}, {"FAKE_PROBE_PID_FILE", pid_file}};
        s->start(o);
        s->choose_preset("ollama");
        s->set_model("local-model");
        s->probe(true);
        REQUIRE(s->busy());
        const long pid = std::stol(caliper_test::read_line(pid_file));
        REQUIRE(alive(pid));
        if (destroy) s.reset();
        else s->shutdown();
        if (!destroy) CHECK_FALSE(s->busy());
        CHECK_FALSE(alive(pid));
        CHECK(read_text(pid_file + ".end") == "stopped");
        caliper_test::end_child((pid_t)pid);   // only a failed check leaves it
    }
}

TEST_CASE("agent settings: a late answer for a model no longer chosen leaves the current tags") {
    const std::string python = CALIPER_BUILDER_TEST_PYTHON;
    if (python.empty()) {
        MESSAGE("caliper_agent_settings_agent skipped: no CALIPER_BUILDER_TEST_PYTHON");
        return;
    }
    const std::string dir = tmp_dir("probe-late");
    write_fake_probe(dir + "/src");
    agent::MemoryKeyStore keys;
    AgentSettings s;
    AgentSettings::Options o = options_in(dir, &keys);
    o.python = fake_probe_python(dir, python);
    o.source = dir + "/src";
    const std::string gate = dir + "/gate";
    o.probe_env = {{"CALIPER_AGENT_OFFLINE", "1"},
                   {"FAKE_PROBE_GATE", gate},
                   {"FAKE_PROBE_ANSWER", R"({"version": 1, "capabilities": {"tools": {"value": false, "source": "probe"}},
                                             "errors": [{"code": "probe.unreachable", "message": "x"}]})"}};
    s.start(o);
    s.choose_preset("ollama");
    s.set_model("first-model");
    s.probe(true);
    REQUIRE(s.busy());
    const int revision = s.revision();
    s.set_model("second-model");   // chosen while the first model's probe runs
    std::ofstream(gate) << "";
    settle(s);
    CHECK(s.probe_answer().problems.empty());
    CHECK_FALSE(contains(s.visible_text(), "Server unreachable"));
    CHECK(s.state().empty());
    CHECK(s.revision() == revision + 1);   // the model's change only
    // The answer for the model chosen now is taken.
    s.probe(true);
    settle(s);
    CHECK(s.probe_answer().problems == std::vector<std::string>{"Server unreachable"});
    CHECK(s.capabilities().tools == std::optional<bool>(false));
    CHECK(s.state() == "No tool calling");
}

TEST_CASE("agent settings: first-run local Ollama detection and offer against a fake local server") {
    const std::string python = CALIPER_BUILDER_TEST_PYTHON;
    if (python.empty()) {
        MESSAGE("caliper_agent_settings_agent skipped: no CALIPER_BUILDER_TEST_PYTHON");
        return;
    }
    const std::string agent_dir = std::string(CALIPER_TEST_SOURCE_ROOT) + "/src/agent/sidecar";
    std::string why;
    auto ollama = test::FakeModelServer::start(
        python, agent_dir, {"--models", "local-qwen,local-llama", "--ollama-tags"}, &why);
    REQUIRE_MESSAGE(ollama, why);
    auto non_ollama = test::FakeModelServer::start(python, agent_dir, {"--models", "other"}, &why);
    REQUIRE_MESSAGE(non_ollama, why);

    // Direct loopback probe: succeeds on an Ollama server and rejects a plain OpenAI server.
    const LocalOllamaOffer hit = probe_local_ollama(ollama->base_url(), 2000);
    CHECK(hit.detected);
    CHECK(hit.base_url == ollama->base_url());
    CHECK(hit.models == std::vector<std::string>{"local-qwen", "local-llama"});
    CHECK(hit.model == "local-qwen");

    const LocalOllamaOffer miss = probe_local_ollama(non_ollama->base_url(), 1000);
    CHECK_FALSE(miss.detected);

    // AgentSettings detects local Ollama asynchronously on first run when no provider is set up.
    const std::string dir = tmp_dir("ollama-first-run");
    agent::MemoryKeyStore keys;
    AgentSettings s;
    AgentSettings::Options o = options_in(dir, &keys);
    o.ollama_detect_url = ollama->base_url();
    o.ollama_detect_timeout_ms = 2000;
    s.start(o);
    REQUIRE(wait_until([&] {
        s.frame();
        return !s.ollama_detecting();
    }, std::chrono::seconds(10)));
    s.frame();
    CHECK(s.has_ollama_offer());
    CHECK(s.state() == "No provider");   // still not auto-activated until accepted
    CHECK(contains(s.visible_text(), "Ollama detected"));
    CHECK(contains(s.visible_text(), "Use Ollama"));
    const WidgetMeasure meas = [](const std::string& t, WidgetFont) { return (float)t.size() * 7.0f; };
    const AgentSettingsLayout lay = layout_agent_settings(s.layout_input({0, 0, 1280, 800}),
                                                          AgentSettingsMetrics::for_text_scale(1.0f), meas);
    CHECK(lay.ollama_tag.w > 0);
    CHECK(lay.use_ollama.w > 0);

    // Accepting the offer writes widget-agent.json and prepares a usable launch.
    const int rev = s.revision();
    REQUIRE(s.accept_ollama_offer());
    CHECK(s.revision() == rev + 1);
    CHECK_FALSE(s.has_ollama_offer());
    CHECK(s.data().preset == "ollama");
    CHECK(s.choice().model == "local-qwen");
    CHECK(s.model_choices() == std::vector<std::string>{"local-qwen", "local-llama"});
    CHECK(s.state().empty());
    const AgentLaunch launch = agent_launch(s.data(), &keys, dir, 1000.0);
    CHECK(launch.usable);
    CHECK(launch.local);
    CHECK(std::find(launch.args.begin(), launch.args.end(), "ollama") != launch.args.end());
    CHECK(std::find(launch.args.begin(), launch.args.end(), "local-qwen") != launch.args.end());

    // Restarting with widget-agent.json already configured skips detection.
    AgentSettings second;
    second.start(o);
    CHECK_FALSE(second.ollama_detecting());
    second.frame();
    CHECK_FALSE(second.has_ollama_offer());
    CHECK(second.data().preset == "ollama");
    CHECK(second.choice().model == "local-qwen");
}

TEST_CASE("agent settings: probe child stays alive on stderr heartbeats and times out on silence") {
    const std::string python = CALIPER_BUILDER_TEST_PYTHON;
    if (python.empty()) {
        MESSAGE("caliper_agent_settings_agent skipped: no CALIPER_BUILDER_TEST_PYTHON");
        return;
    }
    const std::string dir = tmp_dir("probe-watchdog");
    const fs::path caliper_pkg = fs::path(dir) / "src" / "sdk" / "python" / "caliper";
    const fs::path pkg = caliper_pkg / "agent";
    fs::create_directories(pkg);
    std::ofstream(caliper_pkg / "__init__.py") << "";
    std::ofstream(pkg / "__init__.py") << "";
    std::ofstream(pkg / "__main__.py") << R"(import os, sys, time
mode = os.environ.get("FAKE_WATCHDOG_MODE", "heartbeat")
if mode == "heartbeat":
    if os.environ.get("CALIPER_PROBE_HEARTBEAT") != "1":
        sys.exit(2)
    for i in range(18):
        sys.stderr.write(f"[probe] tick {i}\n")
        sys.stderr.flush()
        time.sleep(0.05)
    print('{"version": 1, "capabilities": {"tools": {"value": true, "source": "probe"}}}', flush=True)
else:
    time.sleep(10.0)
)";

    agent::MemoryKeyStore keys;
    // Heartbeats on stderr keep the probe alive well past probe_timeout_ms.
    {
        AgentSettings s;
        AgentSettings::Options o = options_in(tmp_dir("probe-watchdog-live"), &keys);
        o.python = fake_probe_python(dir, python);
        o.source = dir + "/src";
        o.probe_timeout_ms = 500;
        o.probe_env = {{"CALIPER_AGENT_OFFLINE", "1"}, {"FAKE_WATCHDOG_MODE", "heartbeat"}};
        s.start(o);
        s.choose_preset("ollama");
        s.set_model("slow-model");
        s.probe(true);
        settle(s);
        CHECK(s.probe_answer().ran);
        CHECK_MESSAGE(s.probe_answer().failure.empty(), "failure: ", s.probe_answer().failure);
        CHECK(s.capabilities().tools == std::optional<bool>(true));
    }
    // Complete silence past probe_timeout_ms times out cleanly.
    {
        AgentSettings s;
        AgentSettings::Options o = options_in(tmp_dir("probe-watchdog-stall"), &keys);
        o.python = fake_probe_python(dir, python);
        o.source = dir + "/src";
        o.probe_timeout_ms = 250;
        o.probe_env = {{"CALIPER_AGENT_OFFLINE", "1"}, {"FAKE_WATCHDOG_MODE", "stall"}};
        s.start(o);
        s.choose_preset("ollama");
        s.set_model("stalled-model");
        s.probe(true);
        settle(s);
        CHECK_FALSE(s.probe_answer().ran);
        CHECK(s.probe_answer().failure == "Timeout");
    }
}

TEST_SUITE_END();
