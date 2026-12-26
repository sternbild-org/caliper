// The open work of the app: work that can still change the controls of the page. The two script drivers decide with
// it when a `press` has no control to wait for (ControlPress::answer()). docs/development/testing.md lists each item
// with its owner. A live stream, a run, an agent and an open approval are not here, because only something outside
// the app ends them.
#pragma once

#include "app/builder/app_session.h"
#include "app/builder/blueprint_page.h"
#include "app/pages/instrument_page.h"
#include "runtime/ui/control_press.h"

#if CALIPER_WITH_BUILDER
#include "core/session/session.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#endif

#include <utility>
#include <vector>

namespace caliper_host {

// The work that no job and no command carries. CaliperApp reads each fact from its owner.
struct AppWork {
    bool page_change = false;
    bool instrument_open = false;
    bool project_open = false;
    bool stream_open = false;
    bool run_start = false;
    bool run_stop = false;
    bool recent_projects = false;
    bool settings_request = false;
    bool setup_action = false;
    bool demo_python = false;
};

// Call it on the frame thread after a complete draw. `blueprint` is the blueprint page while the app shows it.
inline std::vector<caliper_ui::OpenWork> open_work(AppSession& session, const JobsTray& tray,
                                                   const BlueprintPage* blueprint, const SavePrompt* prompt,
                                                   const AppWork& app) {
    std::vector<caliper_ui::OpenWork> work;
    const auto add = [&](bool open, const char* name, bool drawn_only = false) {
        if (open) work.push_back({name, drawn_only});
    };
    for (const auto& job : tray.jobs())
        if (job.running) work.push_back({"the job " + job.label});
    add(session.opening(), "the open of the workspace");
    add(session.has_command_jobs(), "a command job");
    add(session.script_running(), "the command script");
    add(blueprint ? !blueprint->layout_settled(prompt) : tray.layout_pending(), "the layout of the page");
#if CALIPER_WITH_BUILDER
    if (auto* s = session.session()) add(s->queue().waiting() != 0, "a queued command");
    const auto* panels = blueprint ? blueprint->stroke_runtime() : nullptr;
    add(panels && panels->page_covered(), "the page cover", true);
#endif
    for (const auto& [open, name] : {std::pair{app.page_change, "a page change"},
                                     {app.instrument_open, "the open of an instrument"},
                                     {app.project_open, "the open of a project"},
                                     {app.stream_open, "the open of a stream"},
                                     {app.run_start, "the start of a run"},
                                     {app.run_stop, "the stop of a run"},
                                     {app.recent_projects, "the list of recent projects"},
                                     {app.settings_request, "a request of the agent settings"},
                                     {app.setup_action, "a setup action"},
                                     {app.demo_python, "the check of the Python of a demo"}})
        add(open, name);
    return work;
}

}  // namespace caliper_host
