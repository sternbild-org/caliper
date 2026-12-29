// The provider choice of the inline chat settings: the rows of each preset, the key row over the key store, the saved
// choice, the start of the sidecar, the warnings and notes, and the saved answer of a probe.
#include "app/builder/agent_settings.h"
#include "app/builder/inline_chat_acp.h"
#include "app/builder/inline_chat_app.h"
#include "support/agent_settings_fixture.h"
#include "support/platform/test_proc_posix.h"
#include "support/scoped_env.h"

#include <agent/sidecar/key_store.h>
#include <core/error.h>
#include <core/platform/subprocess.h>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <vector>

using namespace caliper_host;
using namespace settings_test;
namespace agent = caliper_builder::agent;
namespace acp = caliper_builder::acp;
using nlohmann::json;

namespace {

const std::string kKey = "sk-ant-api03-TESTONLY-settings-0123456789abcdefABCDEF";

// A key store that counts what is asked of it, and holds keys in memory. Its
// do_read() is reached only through place_key_in_environment(), a friend of
// the interface; the settings must never reach it.
class SpyKeyStore final : public agent::KeyStore {
public:
    int sets = 0, has_calls = 0, removes = 0, reads = 0;
    std::map<std::string, std::string> keys;

protected:
    caliper_builder::Error do_set(const std::string& p, const std::string& k) override {
        ++sets;
        keys[p] = k;
        return {};
    }
    agent::KeyPresence do_has(const std::string& p) override {
        ++has_calls;
        return {{}, keys.count(p) != 0};
    }
    caliper_builder::Error do_remove(const std::string& p) override {
        ++removes;
        keys.erase(p);
        return {};
    }
    caliper_builder::Error do_read(const std::string& p, std::string* out) override {
        ++reads;
        auto it = keys.find(p);
        if (it == keys.end()) return {"keystore.not_found", "none"};
        *out = it->second;
        return {};
    }
};

void write_cache(const std::string& dir, const std::string& base_url, const std::string& model, json result,
                 json overrides = json::object(), double probed_at = 2.0e9 - 60) {
    json entry = {{"base_url", base_url}, {"model", model}, {"used_at", probed_at}, {"result", result},
                  {"overrides", overrides}};
    if (probed_at > 0) entry["probed_at"] = probed_at;
    std::ofstream(fs::path(dir) / "model-capabilities.json") << json{{"version", 1}, {"entries", {entry}}}.dump();
}

const acp::EnvVar* find_var(const acp::SpawnOptions& s, const std::string& name) {
    for (const auto& v : s.env)
        if (v.name == name) return &v;
    return nullptr;
}

}  // namespace

TEST_SUITE_BEGIN("settings");

TEST_CASE("agent settings: the rows of each preset") {
    const std::string dir = tmp_dir("presets");
    agent::MemoryKeyStore keys;
    AgentSettings s;
    s.start(options_in(dir, &keys));
    CHECK(s.state() == "No provider");
    CHECK(s.key_status() == AgentSettings::KeyStatus::none);
    for (const auto& p : agent::provider_presets()) {
        CAPTURE(p.id);
        s.choose_preset(p.id);
        const AgentSettingsLayoutInput in = s.layout_input({0, 0, 1440, 900});
        CHECK(in.presets.size() == 7);
        CHECK(in.base_url_field == (p.local || p.id == "custom"));
        CHECK(in.key_row == (p.key != agent::KeyNeed::none && p.id != "custom"));   // Custom: after its address
        CHECK(in.efforts.size() == (p.id == "anthropic" ? 5u : 0u));
        CHECK(s.model_choices().size() == (p.id == "anthropic" ? 4u : 0u));
        CHECK(s.choice().base_url_editable == (p.local || p.id == "custom"));
        if (p.local) CHECK(s.choice().base_url == p.base_url.substr(0, p.base_url.size() - (p.base_url.back() == '/')));
    }
    s.choose_preset("custom");
    s.set_base_url("https://models.example.com/v1/");
    CHECK(s.choice().base_url == "https://models.example.com/v1");
    CHECK(s.key_status() == AgentSettings::KeyStatus::not_set);   // Custom's key, named by its address
    CHECK(s.choice().account == agent::custom_key_account("https://models.example.com/v1"));
    CHECK(s.state() == "No model");
    s.set_model("served-model");
    CHECK(s.state().empty());   // a Custom key is optional
    // Hosted presets keep their documented address.
    s.choose_preset("gemini");
    s.set_base_url("https://elsewhere.example.com/v1");
    CHECK(s.choice().base_url == "https://generativelanguage.googleapis.com/v1beta/openai");
    // The effort only where the preset takes one.
    s.set_effort("high");
    CHECK(s.data().current().effort.empty());
    s.choose_preset("anthropic");
    s.set_effort("medium");
    CHECK(s.choice().effort == "medium");
    s.set_effort("extreme");
    CHECK(s.choice().effort == "medium");
}

TEST_CASE("agent settings: the key row only ever writes") {
    const std::string dir = tmp_dir("key");
    SpyKeyStore keys;
    AgentSettings s;
    s.start(options_in(dir, &keys));
    s.choose_preset("anthropic");
    CHECK(s.key_status() == AgentSettings::KeyStatus::not_set);
    CHECK(s.state() == "No key");

    s.begin_key_entry();
    CHECK(s.key_editing());
    s.set_key_text(kKey);
    CHECK_FALSE(s.key_text_empty());
    CHECK(s.save_key());
    CHECK(s.key_text_empty());   // the field's text is wiped
    CHECK_FALSE(s.key_editing());
    CHECK(s.key_status() == AgentSettings::KeyStatus::set);
    CHECK(keys.keys.at("anthropic") == kKey);
    for (const std::string& t : s.visible_text()) CHECK(t.find(kKey) == std::string::npos);
    CHECK(contains(s.visible_text(), "Set"));
    CHECK(contains(s.visible_text(), "Replace"));
    CHECK(contains(s.visible_text(), "Remove"));
    const AgentSettingsLayoutInput in = s.layout_input({0, 0, 1440, 900});
    CHECK(in.key_set);
    CHECK_FALSE(in.key_field);

    // Replace, then Cancel: nothing written, the text wiped.
    s.begin_key_entry();
    s.set_key_text("sk-ant-api03-TESTONLY-other-0123456789");
    s.cancel_key();
    CHECK(s.key_text_empty());
    CHECK(keys.sets == 1);
    // A malformed key is refused and not kept.
    s.begin_key_entry();
    s.set_key_text("has a space 0123456789");
    CHECK_FALSE(s.save_key());
    CHECK(s.key_problem() == "Malformed key");
    CHECK(s.key_text_empty());
    // Remove.
    CHECK(s.remove_key());
    CHECK(s.key_status() == AgentSettings::KeyStatus::not_set);
    CHECK(keys.removes == 1);
    // One key per provider: OpenAI's is its own.
    s.choose_preset("openai");
    s.begin_key_entry();
    s.set_key_text("sk-TESTONLY-openai-0123456789");
    CHECK(s.save_key());
    CHECK(keys.keys.count("openai") == 1);
    CHECK(keys.keys.count("anthropic") == 0);
    // No local server has a key row, and its key cannot be entered.
    s.choose_preset("ollama");
    CHECK(s.key_status() == AgentSettings::KeyStatus::none);
    s.begin_key_entry();
    CHECK_FALSE(s.key_editing());
    // Nothing above asked the store for a key's text.
    CHECK(keys.reads == 0);
}

TEST_CASE("agent settings: widget-agent.json holds the choice and never a key") {
    const std::string dir = tmp_dir("file");
    agent::MemoryKeyStore keys;
    {
        AgentSettings s;
        s.start(options_in(dir, &keys));
        s.choose_preset("lmstudio");
        s.set_base_url("http://127.0.0.1:1234/v1");
        s.set_model("local-model");
        s.choose_preset("anthropic");
        s.set_model("claude-sonnet-5-5");
        s.begin_key_entry();
        s.set_key_text(kKey);
        REQUIRE(s.save_key());
    }
    const std::string text = read_text((fs::path(dir) / "widget-agent.json").string());
    CHECK(text.find(kKey) == std::string::npos);
    CHECK(text.find("sk-") == std::string::npos);
    AgentSettingsData d;
    REQUIRE(read_agent_settings((fs::path(dir) / "widget-agent.json").string(), &d));
    CHECK(d.preset == "anthropic");
    CHECK(d.providers.at("anthropic").model == "claude-sonnet-5-5");
    CHECK(d.providers.at("lmstudio").base_url == "http://127.0.0.1:1234/v1");
    CHECK(d.providers.at("lmstudio").model == "local-model");
    // A file that does not parse leaves the defaults; unknown presets are dropped.
    const std::string bad = (fs::path(dir) / "bad.json").string();
    std::ofstream(bad) << "{not json";
    std::string why;
    CHECK_FALSE(read_agent_settings(bad, &d, &why));
    CHECK(d.preset.empty());
    CHECK_FALSE(why.empty());
    std::ofstream(bad, std::ios::trunc) << R"({"version": 1, "preset": "nope", "providers": {"nope": {"model": "x"}}})";
    CHECK(read_agent_settings(bad, &d));
    CHECK(d.preset.empty());
    CHECK(d.providers.empty());
    // A missing file is the defaults.
    CHECK(read_agent_settings((fs::path(dir) / "missing.json").string(), &d));
}

TEST_CASE("agent settings: a write that fails at the close keeps the previous file") {
    const std::string path = (fs::path(tmp_dir("late-failure")) / "settings.json").string();
    AgentSettingsData d;
    d.preset = "ollama";
    d.providers["ollama"].model = "first-model";
    REQUIRE(write_agent_settings(path, d));
    const std::string before = read_text(path);
    d.providers["ollama"].model = "second-model";
    std::string why;
    bool written;
    {
        const caliper_test::FileSizeLimit limit(8);
        written = write_agent_settings(path, d, &why);
    }
    CHECK_FALSE(written);
    CHECK(why == "cannot write settings.json");
    CHECK(read_text(path) == before);
    CHECK_FALSE(fs::exists(path + ".tmp"));
}

TEST_CASE("agent settings: the sidecar's start-up options") {
    const std::string dir = tmp_dir("launch");
    agent::MemoryKeyStore keys;
    const double now = 2.0e9;
    AgentSettingsData d;
    CHECK(agent_launch(d, &keys, dir, now).why == "No provider");

    d.preset = "anthropic";
    CHECK(agent_launch(d, &keys, dir, now).why == "No key");
    REQUIRE(keys.set("anthropic", kKey).ok());
    d.providers["anthropic"].effort = "low";
    AgentLaunch L = agent_launch(d, &keys, dir, now);
    CHECK(L.usable);
    CHECK(L.args == std::vector<std::string>{"--preset", "anthropic", "--effort", "low", "--cache-dir", dir});
    CHECK(L.account == "anthropic");
    CHECK(L.key_required);
    CHECK_FALSE(L.local);

    d.preset = "ollama";
    CHECK(agent_launch(d, &keys, dir, now).why == "No model");
    d.providers["ollama"].model = "local-model";
    L = agent_launch(d, &keys, dir, now);
    CHECK(L.usable);
    CHECK(L.args == std::vector<std::string>{"--preset", "ollama", "--base-url", "http://localhost:11434/v1", "--model",
                                             "local-model", "--cache-dir", dir});
    CHECK(L.account == "ollama");
    CHECK_FALSE(L.key_required);
    CHECK(L.local);

    d.preset = "custom";
    d.providers["custom"].model = "m";
    CHECK(agent_launch(d, &keys, dir, now).why == "Invalid address");
    d.providers["custom"].base_url = "http://user:pw@127.0.0.1/v1";
    CHECK(agent_launch(d, &keys, dir, now).why == "Invalid address");
    d.providers["custom"].base_url = "https://models.example.com/v1";
    L = agent_launch(d, &keys, dir, now);
    CHECK(L.usable);
    CHECK(L.account == agent::custom_key_account("https://models.example.com/v1"));

    // A model the probe found without tool calling cannot drive Caliper.
    d.preset = "ollama";
    write_cache(dir, "http://localhost:11434/v1", "local-model", {{"tools", {{"value", false}, {"source", "probe"}}}});
    CHECK(agent_launch(d, &keys, dir, now).why == "No tool calling");
    // A stale answer is not relied on; the person's override is, without one.
    write_cache(dir, "http://localhost:11434/v1", "local-model", {{"tools", {{"value", false}, {"source", "probe"}}}},
                json::object(), now - 40.0 * 24 * 3600);
    CHECK(agent_launch(d, &keys, dir, now).usable);
    write_cache(dir, "http://localhost:11434/v1", "local-model", json::object(), {{"tools", false}}, -1);
    CHECK(agent_launch(d, &keys, dir, now).why == "No tool calling");
    write_cache(dir, "http://localhost:11434/v1", "local-model", {{"tools", {{"value", false}, {"source", "probe"}}}},
                {{"tools", true}});
    CHECK(agent_launch(d, &keys, dir, now).usable);
}

TEST_CASE("agent settings: the app's agent from the settings, and its environment") {
    const std::string dir = tmp_dir("app");
    agent::KeyStore* keys = app_key_store(true);   // a hidden app's: in memory
    REQUIRE(keys != nullptr);
    CHECK(dynamic_cast<agent::MemoryKeyStore*>(keys) != nullptr);   // never the system's store
    CHECK(keys == app_key_store(true));
    AppWidgetEnv env;
    env.hidden = true;
    env.workspace = dir;
    env.python = "python3";
    env.source = CALIPER_REPO_ROOT;
    env.api_file = (fs::path(dir) / "api.json").string();
    env.settings_path = (fs::path(dir) / "widget-agent.json").string();
    env.cache_dir = dir;
    bool live = false;
    env.live_attached = [&live] { return live; };
    AcpWidgetAgentOptions o;
    caliper_builder::Error why;

    // No settings and no test script: no provider in a hidden app.
    CHECK_FALSE(app_widget_agent_options(env, &o, &why));
    CHECK(why.code == "chat.no_provider");

    // Ollama on loopback: no key, the GPU note while a run is live.
    AgentSettingsData d;
    d.preset = "ollama";
    d.providers["ollama"] = {"http://127.0.0.1:11434/v1", "local-model", ""};
    REQUIRE(write_agent_settings(env.settings_path, d));
    // Each part that is missing has a code of its own. The provider comes first.
    {
        AppWidgetEnv part = env;
        part.python.clear();
        CHECK_FALSE(app_widget_agent_options(part, &o, &why));
        CHECK(why.code == "chat.not_set_up");
        part = env;
        part.source = dir;   // a folder without the package
        CHECK_FALSE(app_widget_agent_options(part, &o, &why));
        CHECK(why.code == "chat.not_set_up");
        part = env;
        part.api_file.clear();
        CHECK_FALSE(app_widget_agent_options(part, &o, &why));
        CHECK(why.code == "chat.no_api");
        part.api_error = {"chat.no_api_file", "cannot write the file"};
        CHECK_FALSE(app_widget_agent_options(part, &o, &why));
        CHECK(why.code == "chat.no_api_file");
        CHECK(why.message == "cannot write the file");
        part.python.clear();
        part.settings_path.clear();
        CHECK_FALSE(app_widget_agent_options(part, &o, &why));
        CHECK(why.code == "chat.no_provider");
    }
    REQUIRE(app_widget_agent_options(env, &o, &why));
    CHECK(o.keys == keys);
    CHECK(o.provider == "ollama");
    CHECK_FALSE(o.key_required);
    CHECK(std::find(o.argv.begin(), o.argv.end(), "--preset") != o.argv.end());
    CHECK(std::find(o.argv.begin(), o.argv.end(), "local-model") != o.argv.end());
    CHECK(std::find(o.env_remove.begin(), o.env_remove.end(), "CALIPER_AGENT_TEST_SCRIPT") != o.env_remove.end());
    REQUIRE(o.note);
    CHECK(o.note().empty());
    live = true;
    CHECK(o.note() == "Shared GPU");
    {
        AcpWidgetAgent a(o);   // made, not started
        CHECK(a.model_label() == "Shared GPU");
        CHECK(a.available(nullptr));
    }
    live = false;
    acp::SpawnOptions spawn;
    spawn.env = {{"ANTHROPIC_API_KEY", "inherited-0123456789"}, {"CALIPER_MODEL_API_KEY", "inherited-0123456789"}};
    const caliper_test::ScopedEnv offline("CALIPER_AGENT_OFFLINE", "1");
    REQUIRE(agent::place_key_in_environment(*o.keys, o.provider, &spawn).ok());
    CHECK(find_var(spawn, "ANTHROPIC_API_KEY") == nullptr);
    CHECK(find_var(spawn, "CALIPER_MODEL_API_KEY") == nullptr);
    REQUIRE(find_var(spawn, "CALIPER_AGENT_OFFLINE") != nullptr);
    CHECK(find_var(spawn, "CALIPER_AGENT_OFFLINE")->value == "1");

    // The Claude preset: the key only in ANTHROPIC_API_KEY, never in argv.
    d.preset = "anthropic";
    REQUIRE(write_agent_settings(env.settings_path, d));
    CHECK_FALSE(app_widget_agent_options(env, &o, &why));
    CHECK(why.code == "chat.no_provider");
    CHECK(why.message == "No key");
    REQUIRE(keys->set("anthropic", kKey).ok());
    REQUIRE(app_widget_agent_options(env, &o, &why));
    CHECK(o.key_required);
    CHECK_FALSE(o.note);   // not a local server
    for (const auto& a : o.argv) CHECK(a.find(kKey) == std::string::npos);
    acp::SpawnOptions claude;
    REQUIRE(agent::place_key_in_environment(*o.keys, o.provider, &claude).ok());
    REQUIRE(find_var(claude, "ANTHROPIC_API_KEY") != nullptr);
    CHECK(find_var(claude, "ANTHROPIC_API_KEY")->value == kKey);
    CHECK(find_var(claude, "CALIPER_MODEL_API_KEY") == nullptr);
    CHECK(std::count(claude.env_remove.begin(), claude.env_remove.end(), std::string("CALIPER_MODEL_API_KEY")) == 1);
    REQUIRE(keys->remove("anthropic").ok());
}

TEST_CASE("agent settings: the address's warnings") {
    AgentSettingsData d;
    d.preset = "ollama";
    d.providers["ollama"].base_url = "http://192.0.2.10:11434/v1";
    CHECK(agent_base_url_warnings(agent_choice(d)) == std::vector<std::string>{"Remote address", "Unencrypted"});
    d.providers["ollama"].base_url = "https://gpu.example.com/v1";
    CHECK(agent_base_url_warnings(agent_choice(d)) == std::vector<std::string>{"Remote address"});
    d.providers["ollama"].base_url = "http://127.0.0.1:11434/v1";
    CHECK(agent_base_url_warnings(agent_choice(d)).empty());
    d.providers["ollama"].base_url = "http://[::1]:11434/v1";
    CHECK(agent_base_url_warnings(agent_choice(d)).empty());
    d.providers["ollama"].base_url = "ftp://127.0.0.1/v1";
    CHECK(agent_base_url_warnings(agent_choice(d)) == std::vector<std::string>{"Invalid address"});
    d.preset = "custom";
    d.providers["custom"].base_url = "https://models.example.com/v1";
    CHECK(agent_base_url_warnings(agent_choice(d)) == std::vector<std::string>{"Remote address"});
    d.preset = "openai";   // a hosted preset: data leaves by design, no warning
    CHECK(agent_base_url_warnings(agent_choice(d)).empty());
    for (const char* bad : {"http://h/v1?key=1", "http://h/v1#x", "http://h:99999/v1", "http://h /v1", "h/v1", ""})
        CHECK_FALSE(agent_base_url_valid(bad));
    CHECK(agent_url_is_loopback("http://localhost:1234/v1"));
    CHECK(agent_url_is_loopback("http://127.0.0.1/v1"));
    CHECK_FALSE(agent_url_is_loopback("http://127.example.com/v1"));
    CHECK_FALSE(agent_url_is_loopback("http://10.0.0.1/v1"));
}

TEST_CASE("agent settings: the GPU note's condition") {
    AgentSettingsData d;
    CHECK(agent_gpu_note(true, agent_choice(d)).empty());
    d.preset = "ollama";
    CHECK(agent_gpu_note(true, agent_choice(d)) == "Shared GPU");
    CHECK(agent_gpu_note(false, agent_choice(d)).empty());
    d.providers["ollama"].base_url = "http://192.0.2.10:11434/v1";   // another machine's GPU
    CHECK(agent_gpu_note(true, agent_choice(d)).empty());
    d.preset = "custom";
    d.providers["custom"].base_url = "http://127.0.0.1:8080/v1";
    CHECK(agent_gpu_note(true, agent_choice(d)) == "Shared GPU");
    d.preset = "anthropic";
    CHECK(agent_gpu_note(true, agent_choice(d)).empty());
    // Through the component, with its live switch.
    const std::string dir = tmp_dir("gpu");
    agent::MemoryKeyStore keys;
    bool live = true;
    AgentSettings s;
    AgentSettings::Options o = options_in(dir, &keys);
    o.live_attached = [&live] { return live; };
    s.start(o);
    s.choose_preset("lmstudio");
    CHECK(s.gpu_note() == "Shared GPU");
    CHECK(s.layout_input({0, 0, 1440, 900}).note);
    live = false;
    CHECK(s.gpu_note().empty());
}

TEST_CASE("agent settings: the cache note's condition") {
    AgentSettingsData d;
    d.preset = "ollama";
    AgentCapabilities caps;
    caps.context = 262144;
    CHECK(agent_cache_note(agent_choice(d), caps).empty());   // the cache a token takes is unknown
    caps.kv_bytes_per_token = 69632;
    CHECK(agent_cache_note(agent_choice(d), caps) == "Context cache about 18 GB");
    caps.context = 16384;   // about 1.1 GB
    CHECK(agent_cache_note(agent_choice(d), caps).empty());
    caps.context = 57444;   // just under 4 GB
    CHECK(agent_cache_note(agent_choice(d), caps).empty());
    caps.context = 57445;
    CHECK(agent_cache_note(agent_choice(d), caps) == "Context cache about 4 GB");
    caps.context = 262144;
    d.providers["ollama"].base_url = "http://192.0.2.10:11434/v1";   // another machine's memory
    CHECK(agent_cache_note(agent_choice(d), caps).empty());
    d.preset = "custom";   // an Ollama server reached as Custom
    d.providers["custom"].base_url = "http://127.0.0.1:11434/v1";
    CHECK(agent_cache_note(agent_choice(d), caps) == "Context cache about 18 GB");
    d.preset = "anthropic";
    CHECK(agent_cache_note(agent_choice(d), caps).empty());
    // From the probe's answer, and from the cache.
    const AgentProbeAnswer a = parse_probe_answer(R"({"version": 1, "capabilities": {"context_length":
        {"value": 262144, "source": "server"}}, "quirks": {"kv_bytes_per_token": 69632}})");
    CHECK(a.caps.kv_bytes_per_token == std::optional<long long>(69632));
    const std::string dir = tmp_dir("cache-note");
    write_cache(dir, "http://127.0.0.1:1/v1", "m",
                {{"context_length", {{"value", 16384}, {"source", "preset"}}}, {"quirks", {{"kv_bytes_per_token", 69632}}}},
                json::object());
    const AgentCapabilities c = read_cached_capabilities(dir, "http://127.0.0.1:1/v1", "m", 2.0e9);
    CHECK(c.kv_bytes_per_token == std::optional<long long>(69632));
    CHECK(c.context_source == "preset");
}

TEST_CASE("agent settings: the probe's answer and the cache") {
    const AgentProbeAnswer a = parse_probe_answer(R"({"version": 1, "models": ["a", "b"],
        "capabilities": {"tools": {"value": true, "source": "probe"}, "vision": {"value": false, "source": "override"},
                         "context_length": {"value": 32768, "source": "server"}},
        "overrides": {"vision": false}, "errors": [{"capability": "vision", "code": "probe.cut_off", "message": "x"}],
        "warnings": ["w"], "can_drive_caliper": true})");
    CHECK(a.ran);
    CHECK(a.models == std::vector<std::string>{"a", "b"});
    CHECK(a.caps.tools == std::optional<bool>(true));
    CHECK(a.caps.vision == std::optional<bool>(false));
    CHECK(a.caps.vision_source == "override");
    CHECK(a.caps.context == std::optional<long long>(32768));
    CHECK(a.problems == std::vector<std::string>{"Reply cut off"});
    CHECK(parse_probe_answer("not json").failure == "No answer");
    CHECK(probe_problem_name("probe.unreachable") == "Server unreachable");
    CHECK(probe_problem_name("agent.offline") == "Offline");

    const std::string dir = tmp_dir("cache");
    write_cache(dir, "http://127.0.0.1:1/v1", "m",
                {{"tools", {{"value", true}, {"source", "probe"}}}, {"context_length", {{"value", 4096}, {"source", "server"}}}},
                {{"vision", false}});
    const AgentCapabilities c = read_cached_capabilities(dir, "http://127.0.0.1:1/v1/", "m", 2.0e9);
    CHECK(c.tools == std::optional<bool>(true));
    CHECK(c.vision == std::optional<bool>(false));
    CHECK(c.vision_source == "override");
    CHECK(c.context == std::optional<long long>(4096));
    CHECK_FALSE(read_cached_capabilities(dir, "http://127.0.0.1:1/v1", "other", 2.0e9).tools.has_value());
    std::ofstream(fs::path(dir) / "model-capabilities.json", std::ios::trunc) << "garbage";
    CHECK_FALSE(read_cached_capabilities(dir, "http://127.0.0.1:1/v1", "m", 2.0e9).tools.has_value());
}

TEST_SUITE_END();
