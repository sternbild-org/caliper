// inline_chat_app.cpp: the widget agent the app gives the blueprint page's inline
// surface (inline_chat_app.h).
#include "app/builder/inline_chat_app.h"

#include "app/builder/agent_settings.h"
#include "app/builder/inline_chat_acp.h"

#include "protocol/base/app_paths.h"
#include "protocol/caliper_codes.gen.h"
#include "protocol/env_gen.h"
#include "core/names_gen.h"

#include <agent/sidecar/key_store.h>

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>


#ifndef CALIPER_WIDGET_AGENT_SOURCE
#define CALIPER_WIDGET_AGENT_SOURCE ""
#endif

namespace caliper_host {

namespace {

// No agent can start: the prompt names the cause and offers only Ask in chat.
class NoWidgetAgent final : public WidgetAgent {
public:
    explicit NoWidgetAgent(caliper_builder::Error why) : why_(std::move(why)) {}
    bool available(caliper_builder::Error* why) const override {
        if (why) *why = why_;
        return false;
    }
    void start(const WidgetTarget&, const std::string&, const std::vector<std::string>&) override {}
    void prompt(const std::string&, const nlohmann::json&) override {}
    void cancel() override {}
    void close() override {}
    bool poll(WidgetAgentEvent*) override { return false; }

private:
    caliper_builder::Error why_;
};

std::string env_text(const char* name) {
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string();
}


}  // namespace

AppWidgetEnv app_widget_env(bool hidden, const std::string& workspace, const std::string& api_file) {
    namespace fs = std::filesystem;
    AppWidgetEnv e;
    e.hidden = hidden;
    e.workspace = workspace;
    e.python = env_text(caliper_env::kAgentPython);
    if (e.python.empty()) {
        e.python = caliper::managed_python_executable();
    }
    e.source = env_text(caliper_env::kAgentSource);
    if (e.source.empty()) {
        const fs::path built(CALIPER_WIDGET_AGENT_SOURCE);
        std::error_code ec;
        if (!built.empty() && fs::is_directory(built / "sdk" / "python" / "caliper" / "agent", ec)) e.source = built.string();
    }
    if (hidden) e.test_script = env_text(caliper_env::kAgentTestScript);
    e.settings_path = caliper::app_data_path("widget-agent.json");
    e.cache_dir = caliper::app_data_dir();
    // The sidecar's own API file, with an agent token the app issued for it.
    e.api_file = api_file;
    return e;
}

bool app_widget_agent_options(const AppWidgetEnv& env, AcpWidgetAgentOptions* o, caliper_builder::Error* why) {
    auto none = [why](caliper_builder::Error cause) {
        if (why) *why = std::move(cause);
        return false;
    };
    namespace fs = std::filesystem;
    std::error_code ec;
    AgentSettingsData settings;
    if (!env.settings_path.empty()) read_agent_settings(env.settings_path, &settings);
    // A test: the sidecar inherits the script switch, the test's fake key
    // and CALIPER_AGENT_OFFLINE from this process's environment, and no
    // key store is touched.
    const bool scripted = env.hidden && settings.preset.empty() && !env.test_script.empty();
    // The chosen provider, from the settings, with the app's key store: the
    // system's for a normal run, an in-memory one for a hidden app. It is the
    // person's first step, thus its cause comes before the others.
    caliper_builder::agent::KeyStore* keys = scripted ? nullptr : app_key_store(env.hidden);
    AgentLaunch launch;
    if (!scripted) {
        const double now =
            (double)std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        launch = agent_launch(settings, keys, env.cache_dir, now);
        if (!launch.usable) return none({caliper_codes::kChatNoProvider, launch.why});
    }
    if (env.python.empty())
        return none({caliper_codes::kChatNotSetUp, std::string("caliper-agent is not set up (") + caliper_env::kAgentPython + ")"});
    const bool has_source = !env.source.empty();
    const fs::path source(env.source);
    if (has_source && !fs::is_directory(source / "sdk" / "python" / "caliper" / "agent", ec))
        return none({caliper_codes::kChatNotSetUp, "caliper-agent's package is not found", env.source});
    if (env.api_file.empty())
        return none(env.api_error ? env.api_error
                                  : caliper_builder::Error(caliper_codes::kChatNoApi,
                                                           std::string(caliper_names::kProductHttpApiTitle) + " is not running"));

    *o = AcpWidgetAgentOptions{};
    if (has_source) {
        o->argv = {env.python, "-P", "-m", "caliper.agent", "--command-table",
                   (source / "src" / "core" / "commands" / "command_table.json").string(), "--api-file", env.api_file};
        o->env = {{"PYTHONPATH", (source / "sdk" / "python").string()}, {"PYTHONDONTWRITEBYTECODE", "1"}};
    } else {
        o->argv = {env.python, "-P", "-m", "caliper.agent", "--api-file", env.api_file};
        o->env = {{"PYTHONDONTWRITEBYTECODE", "1"}};
    }
    o->cwd = env.workspace;
    if (why) *why = {};
    if (scripted) {
        o->keys = nullptr;
        o->key_required = false;
        o->label = "Scripted";
        return true;
    }
    o->argv.insert(o->argv.end(), launch.args.begin(), launch.args.end());
    o->keys = keys;
    o->provider = launch.account;
    o->key_required = launch.key_required;
    o->env_remove = {caliper_env::kAgentTestScript};
    if (launch.local && env.live_attached) {
        std::function<bool()> live = env.live_attached;
        o->note = [live] { return live() ? std::string("Shared GPU") : std::string(); };
    }
    return true;
}

std::unique_ptr<WidgetAgent> make_app_widget_agent(const AppWidgetEnv& env, caliper_builder::Error* why) {
    AcpWidgetAgentOptions o;
    caliper_builder::Error cause;
    const bool ready = app_widget_agent_options(env, &o, &cause);
    if (why) *why = cause;
    if (!ready) return std::make_unique<NoWidgetAgent>(std::move(cause));
    return std::make_unique<AcpWidgetAgent>(std::move(o));
}

}  // namespace caliper_host
