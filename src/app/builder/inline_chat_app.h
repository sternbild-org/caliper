#pragma once
// ============================================================================
// inline_chat_app.h: how the app gives the blueprint page's inline surface its agent
// (inline_chat_surface.h, inline_chat_acp.h; design/widget-agent.md). The agent is
// caliper-agent over AcpClient when it can start, and an agent that is never
// available otherwise, which leaves the prompt with the cause and only Ask in
// chat.
//
// What it needs, with the code of the cause without it:
//   - an interpreter with the sidecar's dependencies, CALIPER_AGENT_PYTHON;
//     until caliper-agent is packaged with a Python runtime there is no
//     other way to find it (chat.not_set_up);
//   - the sidecar's package and the command table, from this build's source
//     tree (CALIPER_AGENT_SOURCE overrides the folder that holds
//     sdk/python/caliper/agent/ and src/core/commands/command_table.json)
//     (chat.not_set_up);
//   - Caliper API running for this process, and an API file of the
//     sidecar's own that the app gives it, with a token of the origin agent
//     issued for it (AppApi::issue_agent_file()), which the sidecar reads to
//     reach the session's commands (chat.no_api, or chat.no_api_file when
//     the app cannot make the file);
//   - the widget agent's settings (agent_settings.h): widget-agent.json in the
//     app-data folder names the preset, the base URL, the model and the
//     effort, which reach the sidecar as --preset, --base-url, --model,
//     --effort and --cache-dir (the probe's cache in the app-data folder). No
//     provider until a preset is chosen, the required key is set and the
//     model is not known to lack tool calling (agent_launch();
//     chat.no_provider). This cause comes first, before the others;
//   - the provider's key, from the app's key store (app_key_store()), placed
//     only in the sidecar's environment at spawn (place_key_in_environment(),
//     which also passes CALIPER_AGENT_OFFLINE through when the app has it and
//     removes the test switch); a local server gets none.
//
// Tests and screenshots. A hidden app (--hidden) never touches the system's
// key store: its store is an in-memory one. When its settings choose no preset
// and its environment holds CALIPER_AGENT_TEST_SCRIPT, which only a test
// sets, the sidecar inherits the switch with the rest of the app's
// environment and plays that script instead of a model, and the prompt row
// names the agent "Scripted"; a hidden app with neither has no provider. A
// normal run ignores the switch.
//
// Built only with CALIPER_WITH_BUILDER.
// ============================================================================
#include "app/builder/inline_chat_agent.h"

#include <functional>
#include <memory>
#include <string>

namespace caliper_host {

struct AppWidgetEnv {
    bool hidden = false;
    std::string workspace;     // the session's folder: the sidecar's cwd
    std::string api_file;      // the sidecar's own API file (an agent token), or "" without one
    caliper_builder::Error api_error;   // why the app cannot make that file, or none when the API is not running
    std::string python;        // CALIPER_AGENT_PYTHON
    std::string source;        // the folder with sdk/python/caliper/agent/ and src/core/commands/ (CALIPER_AGENT_SOURCE or the build's)
    std::string test_script;   // CALIPER_AGENT_TEST_SCRIPT, read only when hidden
    std::string settings_path; // widget-agent.json in the app-data folder; "" chooses no provider
    std::string cache_dir;     // the probe's cache (model-capabilities.json): the app-data folder
    std::function<bool()> live_attached;   // a live run is attached: the GPU note's condition
};

struct AcpWidgetAgentOptions;

// The sidecar's options for that environment, without starting it: false,
// with the cause in `why`, when no agent can start.
bool app_widget_agent_options(const AppWidgetEnv& env, AcpWidgetAgentOptions* out, caliper_builder::Error* why);

// The environment of this process: the variables above, and the sidecar's
// API file, which the app issued for it ("" without one).
AppWidgetEnv app_widget_env(bool hidden, const std::string& workspace, const std::string& api_file = {});

// The agent for that environment; never null. `why`, when given, has the
// cause when none can start.
std::unique_ptr<WidgetAgent> make_app_widget_agent(const AppWidgetEnv& env, caliper_builder::Error* why = nullptr);

}  // namespace caliper_host
