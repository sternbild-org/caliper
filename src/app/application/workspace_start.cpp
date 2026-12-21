// Choose and restore the workspace at startup.
// CaliperApp owns the state. The frame thread handles errors within the app.
#include "app/application/application.h"
#include "app/builder/app_hooks.h"
#include "app/builder/app_session.h"
#include "app/pages/recent_workspaces.h"
#include "app/pages/workspace_restore.h"
#include "cli/cli.h"
#include "protocol/base/app_paths.h"
#include "protocol/env_gen.h"
#include <cstdlib>
#include <string>
#include <utility>

// The builder session's workspace (app_session_options()), whose
// instruments/ folder the loader searches for blueprint-based instruments.
// Before initialize(); reading it creates nothing.
void CaliperApp::set_workspace(std::string dir) { workspace_dir_ = std::move(dir); }

// The workspace at launch (launch_choice, recent_workspaces.h): the last
// workspace, a project or a demo, reopens, as JetBrains reopens the last
// project on startup; a workspace that the command line names, a live link
// to attach (--url) and CALIPER_AUTOLAUNCH keep the start screen, as before.
void CaliperApp::choose_launch_workspace(const caliper_host::CommandLine& cl) {
    recent_projects_ = caliper_host::RecentProjects(caliper::app_data_path("recent-projects.json"));
    if (std::string why; !recent_projects_.load(&why)) landing_.log("recent projects not read", "recent-projects.json", why);
    const caliper_host::AppSession::Options options = caliper_host::app_session_options(cl);
    const char* autolaunch = std::getenv(caliper_env::kAutolaunch);
    const bool named = options.chosen || cl.command != caliper_host::CommandLine::Command::Run || !cl.url.empty() ||
                       (autolaunch && *autolaunch);
    if (named) {
        workspace_dir_ = caliper_host::landing_workspace(cl);
        return;
    }
    launch_ = caliper_host::launch_choice(false, {}, options.workspace, recent_projects_.projects(),
                                          caliper_host::last_demo(caliper::demo_workspaces_root()),
                                          caliper::demo_workspaces_root());
    workspace_dir_ = launch_.workspace;
}

// After the session started: the reopened workspace shows, a demo's
// without starting a run (a run starts only with the person's Launch);
// a newest project whose folder is gone leaves the start screen with its
// row selected and NOT FOUND, and says so in the Event Log.
void CaliperApp::reopen_at_launch() {
    if (!launch_.missing.empty()) {
        landing_.select_project(launch_.missing);
        landing_.log("project not opened", home_relative(launch_.missing), "the folder is not there");
    }
    if (!launch_.reopen) return;
#if CALIPER_WITH_BUILDER
    if (!launch_.demo.empty()) {
        pending_demo_launch_id_ = launch_.demo;
        demo_without_run_ = true;
        return;
    }
#endif
    show_project_workspace();
}
