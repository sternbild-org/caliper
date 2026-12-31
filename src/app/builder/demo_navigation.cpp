// The frame thread changes the demo only after the prompt releases the
// open document. A cancellation leaves the caller's navigation state intact.
// A build without the builder has no editable demo document.
#if CALIPER_WITH_BUILDER
#include "app/builder/demo_open.h"
#include "app/builder/save_prompt.h"
#include "protocol/base/app_paths.h"

#include <filesystem>
#include <utility>

namespace caliper_host {

namespace {
bool own_workspace(const std::string& current, const BuiltInDemo& demo) {
    const auto target = std::filesystem::path(caliper::demo_workspaces_root()) / demo.id / "workspace";
    std::error_code ec;
    return std::filesystem::equivalent(current, target, ec);
}
}  // namespace

// On a switch, check the document in each workspace before leaving or replacing it.
void request_demo_workspace(SavePrompt& prompt, const std::string& current, const BuiltInDemo& demo,
                            std::function<void()> launch, std::function<void()> dropped) {
    if (!own_workspace(current, demo))
        prompt.ask("open " + demo.title, std::move(launch), {}, nullptr, false, std::move(dropped));
    else if (!prompt.waiting())
        launch();
}

bool demo_needs_answer(SavePrompt& prompt, AppSession& app, const std::string& current, const PreparedDemo& result,
                       std::function<void()> dropped) {
    if (result.cancelled || !result.error.empty()) return false;
    if (prompt.waiting()) return true;
    if (own_workspace(current, result.demo) || prompt.answered_for(app)) return false;
    // The answer needs no action here: the next call sees it.
    request_demo_workspace(prompt, current, result.demo, [] {}, std::move(dropped));
    return true;
}

void open_demo_document(SavePrompt& prompt, const BuiltInDemo& demo, const std::string& requested,
                        DemoNavigation navigation, std::function<void()> resume) {
    // An explicit instrument takes precedence over the demo's start instrument.
    const auto part = requested.empty() ? demo_start_instrument(demo) : requested;
    prompt.ask("open " + demo.title, [navigation, part] {
        navigation.pending_document = part;
        navigation.source = {"ui"};  // The person requested the switch in the app.
        navigation.pending_mnist_script_open = navigation.mnist_script_launch;
        navigation.opening = true;
    }, part, std::move(resume), requested.empty());
}

}  // namespace caliper_host
#endif
