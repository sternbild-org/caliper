#include "app/pages/workspace_restore.h"
#include "app/pages/recent_workspaces.h"
#include "app/shell/stderr_line.h"
#include "cli/cli.h"
#include "protocol/base/app_paths.h"
#include "protocol/env_gen.h"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>

#if CALIPER_WITH_BUILDER
#include "core/workspace/workspace_files.h"
#include "app/shell/demo_workspace.h"
#include <core/blueprint/blueprint.h>
#include <iostream>
#endif

namespace caliper_host {

std::string landing_workspace(const CommandLine& cl) {
    const auto choice = workspace_choice(cl, std::getenv(caliper_env::kWorkspace), caliper::default_workspace_dir());
#if CALIPER_WITH_BUILDER
    // Only a normal launch without a workspace can restore the last demo.
    if (choice.chosen || cl.command != CommandLine::Command::Run) return choice.dir;
    const std::filesystem::path root(caliper::demo_workspaces_root());
    std::string id;
    if (!caliper_workspace::read_regular(root, "last-demo", caliper_builder::blueprint::limits::kIdChars, id) &&
        is_valid_demo_id(id)) {
        const auto folder = std::filesystem::path(id) / "workspace";
        // A removed demo falls back to the default workspace. Ignore symlinks.
        if (!caliper_workspace::read_regular(root, folder / "session/state.json",
                [](std::FILE*, std::uintmax_t) { return std::error_code{}; }))
            return (root / folder).string();
    }
#endif
    return choice.dir;
}

LastDemo last_demo(const std::string& demo_root) {
    LastDemo last;
#if CALIPER_WITH_BUILDER
    const std::filesystem::path root(demo_root);
    std::string id;
    if (caliper_workspace::read_regular(root, "last-demo", caliper_builder::blueprint::limits::kIdChars, id) ||
        !is_valid_demo_id(id))
        return last;
    const auto folder = std::filesystem::path(id) / "workspace";
    // A removed demo does not reopen. Symlinks are ignored, as in landing_workspace().
    if (caliper_workspace::read_regular(root, folder / "session/state.json",
                                        [](std::FILE*, std::uintmax_t) { return std::error_code{}; }))
        return last;
    std::error_code ec;
    const auto written = std::filesystem::last_write_time(root / "last-demo", ec);
    if (ec) return last;
    // The file's age on its own clock, taken from the system clock's now:
    // C++17 has no conversion between the two clocks.
    const auto age = std::filesystem::file_time_type::clock::now() - written;
    const auto at = std::chrono::system_clock::now() - std::chrono::duration_cast<std::chrono::system_clock::duration>(age);
    last.id = id;
    last.opened_unix_ms = std::chrono::duration_cast<std::chrono::milliseconds>(at.time_since_epoch()).count();
#else
    (void)demo_root;
#endif
    return last;
}

#if CALIPER_WITH_BUILDER
void remember_demo_workspace(const std::string& id) {
    if (auto ec = caliper_workspace::write_regular(caliper::demo_workspaces_root(), "last-demo", id))
        caliper_host::StderrLine() << "[session] Could not remember the demo workspace: " << ec.message();
}

#endif

}  // namespace caliper_host
