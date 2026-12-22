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

// On a switch, check the document in each workspace before leaving or replacing it.
void request_demo_workspace(SavePrompt& prompt, const std::string& current, const BuiltInDemo& demo,
                            std::function<void()> launch) {
    const auto target = std::filesystem::path(caliper::demo_workspaces_root()) / demo.id / "workspace";
    std::error_code ec;
    if (!std::filesystem::equivalent(current, target, ec))
        prompt.ask("open " + demo.title, std::move(launch));
    else if (!prompt.waiting())
        launch();
}

void open_demo_document(SavePrompt& prompt, const BuiltInDemo& demo, const std::string& requested,
                        DemoNavigation navigation, std::function<std::string()> resume) {
    // An explicit instrument takes precedence over the demo's start instrument.
    const auto part = requested.empty() ? demo_start_instrument(demo) : requested;
    prompt.ask("open " + demo.title, [navigation, part] {
        navigation.pending_document = part;
        navigation.source = {"ui"};  // The person requested the switch in the app.
        navigation.pending_mnist_script_open = navigation.mnist_script_launch;
        navigation.opening = true;
        navigation.pending_run = part;
        navigation.pending_mnist_script_run = navigation.mnist_script_launch;
    }, part, [navigation, resume = std::move(resume), fallback = demo_start_instrument(demo)] {
        // A restored workspace can have no open instrument.
        const std::string id = resume();
        navigation.pending_run = id.empty() ? fallback : id;
        navigation.pending_mnist_script_run = navigation.mnist_script_launch;
    }, requested.empty());
}

}  // namespace caliper_host
#endif
