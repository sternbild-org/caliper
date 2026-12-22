// The frame thread owns the instrument catalog and page resources.
// Launch failures return to the caller or appear on the start screen.
#include "app/application/application.h"
#include "app/application/instrument_start.h"
#include "app/api/app_api.h"
#include "app/api/command_gateway.h"
#include "app/api/process_start.h"
#include "app/builder/app_session.h"
#include "app/builder/blueprint_page.h"
#include "app/pages/instrument_page.h"
#include "app/shell/stderr_line.h"
#include "cli/cli.h"
#include "core/jobs/job_system.h"
#include "protocol/base/app_paths.h"
#include "protocol/caliper_codes.gen.h"
#include "protocol/env_gen.h"
#include "runtime/instrument_host/host_services.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "runtime/instrument_host/instrument_manifest.h"
#include "runtime/instrument_host/surface_session.h"
#include <GLFW/glfw3.h>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <imgui.h>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#if CALIPER_WITH_BUILDER
#include "app/builder/demo_files.h"
#include "app/shell/demo_workspace.h"
#include <caliper/services/jobs_v1.h>
#include <core/session/runner_commands.h>
#include <iostream>
#include <memory>
#endif

namespace caliper_app {

void CaliperApp::scan_instruments() {
#if CALIPER_WITH_BUILDER
    refresh_external_demos();
#endif
    caliper_surface::configure(*loader_, *renderer_, [this] {
        return agent_settings_open() || save_prompt_.is_open();
    }, [this](const std::string& id) { session_->request_instrument_stop(id); });
#if CALIPER_WITH_BUILDER
    // A folder that waits in staging after a stopped update is resolved in a job. The UI thread only looks.
    if (!workspace_dir_.empty() && caliper_host::has_staged_removals(workspace_dir_, {}))
        caliper_host::host_job_system().submit(
            "demo removals",
            [](void* user, const CaliperJobControl*) {
                std::unique_ptr<std::string> workspace(static_cast<std::string*>(user));
                caliper_host::resolve_demo_removals(*workspace, {}, [](const std::string& event, const std::string& detail) {
                    std::cerr << "[demo] " << event << ": " << detail << std::endl;
                });
            },
            new std::string(workspace_dir_));
#endif
    loader_->set_workspace(workspace_dir_);
    for (const std::string& dir : caliper_host::instrument_search_dirs(
             instrument_dirs_, std::getenv(caliper_env::kInstrumentPath),
             caliper::user_instruments_dir(), caliper::shipped_instruments_dir(), workspace_dir_))
        log_scan(dir, loader_->scan(dir));
#if CALIPER_WITH_BUILDER
    for (const auto& dir : caliper_host::installed_demo_instrument_dirs(external_demos_))
        log_scan(dir, loader_->scan(dir));
    for (int i = 0; i < loader_->count(); ++i)
        if (!demo_for_instrument(loader_->at(i)).empty()) loader_->at(i).manifest.tag = "Demo";
    save_prompt_.instruments.set_catalog(*loader_, active_demo_ ? &*active_demo_ : nullptr);
#endif
}

// The workspace id of a blueprint-based instrument found in the workspace's
// instruments/ folder (its folder's name, which instrument.open takes), or
// "" for one found elsewhere.
std::string CaliperApp::workspace_instrument_id(const caliper_host::InstrumentEntry& a) const {
    return loader_->saved_id(a);
}

void CaliperApp::request_blueprint_open(const std::string& id, const caliper_api::CommandSource& source) {
    // Submit in input order. Only a session that has yet to open or a demo that owns
    // the page's answer slot needs to defer the request.
    if (!mnist_script_open_inflight_ && pending_blueprint_open_.empty() &&
        blueprint_page_->request_open(*session_, id, source)) return;
    pending_blueprint_open_ = id;
    pending_blueprint_source_ = source;
    pending_mnist_script_open_ = false;
}

// Once per frame, after the session's: a pending launch of a workspace
// blueprint-based instrument goes out as instrument.open, its refusal goes to
// Activity, and every instrument.open that succeeded shows the blueprint
// page. Completed file commands also refresh the workspace's instrument list.
void CaliperApp::note_blueprint_instruments() {
    // request_open replaces the page's open future. Consume the script's
    // own answer before a later launch can use that slot.
    if (mnist_script_open_inflight_) note_blueprint_open_answers();
    if (!mnist_script_open_inflight_ && !pending_blueprint_open_.empty()) {
        if (session_->session()) {
            const bool submitted = blueprint_page_->request_open(*session_, pending_blueprint_open_,
                                                                 pending_blueprint_source_);
            mnist_script_open_inflight_ = std::exchange(pending_mnist_script_open_, false) && submitted;
            if (!submitted) {
                demo_open_inflight_ = false;
#if CALIPER_WITH_BUILDER
                pending_demo_run_.clear();
                pending_mnist_script_run_ = false;
#endif
            }
            pending_blueprint_open_.clear();
        } else if (const std::string open_error = session_->open_error(); !open_error.empty()) {
            landing_.log("launch failed", pending_blueprint_open_, open_error);
#if CALIPER_WITH_BUILDER
            if (demo_open_inflight_ && demo_launch_by_person_ && !pending_demo_run_.empty())
                demo_launch_without_child_ = open_error;
#endif
            pending_blueprint_open_.clear();
            demo_open_inflight_ = false;
#if CALIPER_WITH_BUILDER
            if (pending_mnist_script_open_ && pending_mnist_script_run_ && blueprint_ui_)
                blueprint_ui_->mnist_launch_refused();
            pending_demo_run_.clear();
            pending_mnist_script_run_ = false;
#endif
            pending_mnist_script_open_ = false;
        } else {
            // A launch before the session started (CALIPER_AUTOLAUNCH)
            // opens the default workspace here.
            session_->ensure_open();
        }
    }
    note_blueprint_open_answers();
    if (blueprint_page_->take_open(*session_)) {
        demo_open_inflight_ = false;
        // An agent never ends the person's running instrument: on a
        // library instrument's page its blueprint opens in the session, and the
        // page stays.
        if (page_ == AppPage::Instrument && blueprint_page_->opened_by_agent()) note_agent_blueprint();
        else open_blueprint_page();
    }
    // A new blueprint (New Instrument, or a drop with none open): the page in build mode.
    if (blueprint_page_->take_new()) {
        open_blueprint_page();
        blueprint_page_->set_build_mode(true);
        new_pending_ = false;
        drop_new_asked_ = false;   // the drop's new blueprint is made: it goes into it, wherever the person is now
    }
    refresh_workspace_instruments();
}

void CaliperApp::refresh_workspace_instruments() {
    const uint64_t saved = session_->instruments_saved();
    if (saved == instruments_saved_) return;
    instruments_saved_ = saved;
    const int sel = landing_.selected_index();
    const std::string selected = sel >= 0 && sel < loader_->count() ? loader_->at(sel).manifest.id : "";
    const std::string shown = blueprint_entry_;
    if (loader_->rescan_workspace(&active_instrument_) < 0) return;
#if CALIPER_WITH_BUILDER
    save_prompt_.instruments.set_catalog(*loader_, active_demo_ ? &*active_demo_ : nullptr);
#endif
    if (!selected.empty()) landing_.select(loader_->find(selected));
    // The open instrument stays ACTIVE when the scan replaces its entry.
    if (page_ == AppPage::Blueprint) {
        const int now = workspace_blueprint_entry(blueprint_page_->instrument_id());
        if (now >= 0) mark_blueprint_entry(now);
        else if (!shown.empty()) mark_blueprint_entry(loader_->find(shown));
    }
}

// File commands can answer from the worker before the frame refreshes the loader.
std::string CaliperApp::listed_instruments_json() {
    refresh_workspace_instruments();
    return caliper_host::instruments_json(*loader_);
}

// The entry of the workspace's blueprint-based instrument `id` (its folder's
// name), or -1.
int CaliperApp::workspace_blueprint_entry(const std::string& id) const {
    if (id.empty()) return -1;
    for (int i = 0; i < loader_->count(); i++) {
        const caliper_host::InstrumentEntry& e = loader_->at(i);
        if (e.manifest.kind == caliper_host::InstrumentKind::Blueprint &&
            (e.status == caliper_host::InstrumentStatus::Ready ||
             e.status == caliper_host::InstrumentStatus::Active) &&
            workspace_instrument_id(e) == id)
            return i;
    }
    return -1;
}

// One Activity line per instrument directory scanned, the path written from
// the home folder ("~/...") so the OBJECT column shows the part that
// differs between the two scan locations.
void CaliperApp::log_scan(const std::string& dir, int added) {
    landing_.log("scanned", home_relative(dir),
                 std::to_string(added) + (added == 1 ? " instrument" : " instruments"));
}

// A launch from the landing screen (a row, Enter, Launch, the command
// line): an instrument of the workspace replaces the open blueprint, so it asks
// "Save changes to <name>?" first when the open blueprint has unsaved changes,
// and the open blueprint's own instrument shows its page, unsaved changes and
// all, instead of reading its file again. Other instruments launch at
// once. app.launch and the API's launch never come here: an agent's
// request is not the person's.
void CaliperApp::launch_from_landing(int idx) {
    if (idx < 0 || idx >= loader_->count()) return;
    const caliper_host::InstrumentEntry& a = loader_->at(idx);
#if CALIPER_WITH_BUILDER
    if (const auto demo = demo_for_instrument(a); !demo.empty()) {
        request_launch_demo(demo, std::filesystem::path(a.folder).filename().string());
        return;
    }
#endif
    const std::string ws_id = a.manifest.kind == caliper_host::InstrumentKind::Blueprint ? workspace_instrument_id(a) : "";
    auto launch = [this, id = a.manifest.id] {
#if CALIPER_WITH_BUILDER
        if (auto* s = session_->session()) {
            s->queue().submit(caliper_host::instrument_command("app.launch", id, {"ui"}));
            return;
        }
#endif
        // A library can run before the first workspace exists, also in a build without a session.
        const int i = loader_->find(id);
        if (i >= 0) launch_instrument(i);
    };
    if (ws_id.empty()) launch();
    else save_prompt_.ask("open " + a.manifest.name, std::move(launch), ws_id, [this] { show_current_blueprint(); });
}

// The library file whose native code launch_by_id() would start now, from the
// same scan and the same page (caliper_host::started_library()).
std::optional<std::string> CaliperApp::started_library(const std::string& id) {
    refresh_workspace_instruments();
    const int i = loader_->find(id);
    if (i < 0) return std::nullopt;
    return caliper_host::started_library(loader_->at(i), page_ == AppPage::Instrument && active_instrument_ == i);
}

// The session's app.launch, after the approval policy: opens that instrument's
// page as a click on its row does. The page shown goes first, as Home takes it:
// an instrument is torn down, and an attached live session stays attached.
// `source` is the caller of the command.
caliper_host::LaunchOutcome CaliperApp::launch_by_id(const std::string& id, const caliper_api::CommandSource& source) {
    if (pending_home_)
        return {409, "The previous instrument is still closing.", caliper_codes::kAppLaunchRefused};
    refresh_workspace_instruments();
    const int i = loader_->find(id);
    if (i < 0)
        return {404, "no instrument with the id " + id + " in the search folders (GET /v0/instruments lists them)",
                caliper_codes::kAppInstrumentNotFound};
    if (loader_->at(i).manifest.kind == caliper_host::InstrumentKind::Blueprint) {
        const auto& a = loader_->at(i);
        if (page_ == AppPage::Blueprint && a.status == caliper_host::InstrumentStatus::Active)
            return {200, caliper_host::launched_json(a.manifest.id, a.manifest.version, true), ""};
        if (a.status != caliper_host::InstrumentStatus::Ready)
            return {409,
                    id + " cannot be launched (" + caliper_host::instrument_status_word(a.status) + "): " +
                        a.status_text,
                    caliper_codes::kAppLaunchRefused};
        // The page opens with the instrument.open that this sends, a frame
        // or two later. One of the workspace that would replace unsaved
        // changes from an origin under review waits for the person's
        // approval, and the answer says so rather than "launched"; it
        // reads the state now, so it claims no more than that.
        const caliper_host::BlueprintPage::OpenReview review =
            workspace_instrument_id(a).empty() ? caliper_host::BlueprintPage::OpenReview::opens
                                               : caliper_host::BlueprintPage::open_review(*session_, source);
        std::string why;
        if (!launch_blueprint_instrument(i, &why, source))
            return {409, id + " failed to launch: " + why, caliper_codes::kAppLaunchFailed};
        const auto& b = loader_->at(loader_->find(id));
        if (pending_home_)
            return {200, caliper_host::launch_pending_json(b.manifest.id, b.manifest.version, "PENDING",
                                                           "Waiting for instrument cleanup."), ""};
        if (review == caliper_host::BlueprintPage::OpenReview::waits)
            return {200,
                    caliper_host::launch_pending_json(
                        b.manifest.id, b.manifest.version, "PENDING_APPROVAL",
                        "Accepted, not open yet: opening it would replace the open blueprint's unsaved changes, so it "
                        "waits for the person's approval in the app. blueprint.get names the open blueprint once it has "
                        "opened; if the person denies it, the open blueprint stays as it is."),
                    ""};
        if (review == caliper_host::BlueprintPage::OpenReview::unknown)
            return {200,
                    caliper_host::launch_pending_json(
                        b.manifest.id, b.manifest.version, "PENDING",
                        "Accepted, not open yet: the app is running a long command, so the open waits for it, and "
                        "then for the person's approval if the open blueprint has unsaved changes by then. blueprint.get "
                        "names the open blueprint once it has opened."),
                    ""};
        return {200, caliper_host::launched_json(b.manifest.id, b.manifest.version, false), ""};
    }
    const bool current = page_ == AppPage::Instrument && active_instrument_ == i;
    return caliper_host::launch_library(*loader_, i, current, [&]() -> std::optional<bool> {
        if (page_ == AppPage::Instrument && !leave_instrument_page()) {
            launch_after_home(id, source);
            return std::nullopt;
        }
        if (page_ == AppPage::Live) leave_live_page();
        else if (page_ == AppPage::Blueprint) leave_blueprint_page();
        launch_instrument(i);
        return page_ == AppPage::Instrument && active_instrument_ == i;
    });
}

void CaliperApp::launch_after_home(std::string id, caliper_api::CommandSource source) {
    std::function<bool()> other_library = [] { return false; };
#if CALIPER_WITH_BUILDER
    // The decision on an agent's launch covers the library file as it is now.
    // The person's own launch names the instrument and not a file.
    if (source.origin != "ui") {
        std::optional<caliper_builder::ReviewedFile> reviewed;
        if (const auto library = started_library(id)) reviewed.emplace(*library);
        other_library = [this, id, reviewed] {
            const auto library = started_library(id);
            return library && !(reviewed && reviewed->same(*library));
        };
    }
#endif
    // A catalog refresh can move the target before the last worker returns.
    after_home_ = [this, id = std::move(id), source = std::move(source), other_library = std::move(other_library)] {
        if (other_library()) {
            landing_.log("launch failed", id,
                         "The library file changed while the previous instrument closed. Launch it again.");
            return;
        }
        auto answer = launch_by_id(id, source);
        if (answer.status != 200) landing_.log("launch failed", id, answer.body);
    };
}

void CaliperApp::launch_instrument(int idx) {
    if (idx < 0 || idx >= loader_->count()) return;
    if (loader_->at(idx).manifest.kind == caliper_host::InstrumentKind::Blueprint) {
        std::string why;
        launch_blueprint_instrument(idx, &why);
        return;
    }
    const std::string name = loader_->at(idx).manifest.name;
    landing_.log("launch", name);
    // Home returns to this row, however the launch came (a row, Enter,
    // CALIPER_AUTOLAUNCH), so a quarantine lands on its reason.
    landing_.select(idx);
    if (caliper_host::start_instrument(
            *loader_, idx, [&] { return loader_->launch(idx, caliper_host::instrument_host_proto()); },
            [&] { end_jobs(idx); })) {
        enter_instrument(idx);
    } else {
        // The loader marked the entry Failed with the reason; say it in
        // Activity too, so the attempt is not silent.
        landing_.log("launch failed", name, loader_->at(idx).status_text);
    }
}

// The Inspector's Restart (C++ exception quarantines only, see
// InstrumentLoader::restartable): unload the stale instance, launch afresh.
void CaliperApp::restart_instrument(int idx) {
    if (!loader_->restartable(idx)) return;
    const std::string name = loader_->at(idx).manifest.name;
    landing_.log("restart", name);
    landing_.select(idx);
    if (caliper_host::start_instrument(
            *loader_, idx, [&] { return loader_->restart(idx, caliper_host::instrument_host_proto()); },
            [&] { end_jobs(idx); })) {
        enter_instrument(idx);
    } else {
        landing_.log("restart failed", name, loader_->at(idx).status_text);
    }
}

void CaliperApp::enter_instrument(int idx) {
    active_instrument_ = idx;
    page_view_.enter();
    last_frame_time_ = glfwGetTime();
    page_ = AppPage::Instrument;
    glfwSetWindowTitle(window_, app_window_title(loader_->at(idx).manifest.name).c_str());
}

// New Instrument on the workspace page (F3, the "+" at the end of the
// instrument tabs, and the empty project's action): a new instrument in
// build mode, after "Save changes to <name>?" when the open one has
// unsaved changes.
void CaliperApp::request_new_instrument() {
    save_prompt_.ask("new instrument", [this] { new_blueprint({}); });
}

// A launch of a blueprint-based instrument (a row, Enter, CALIPER_AUTOLAUNCH,
// app.launch, POST /v0/instruments/{id}/launch): its blueprint is checked, then
// one in the workspace opens through the session's instrument.open, from
// the origin of who asked (`origin`: "ui" for the person's own launch,
// else the app.launch's or the API token's, so that an agent's replacement
// of unsaved changes waits on an approval card), as soon as the session is
// open, and the page follows that command as for any origin; one found
// elsewhere is drawn from its file without becoming the open blueprint. False,
// with the reason in Activity, when its blueprint does not validate or its file
// does not read.
bool CaliperApp::launch_blueprint_instrument(int idx, std::string* why, const caliper_api::CommandSource& source) {
#if CALIPER_WITH_BUILDER
    if (const auto demo = demo_for_instrument(loader_->at(idx)); !demo.empty()) {
        request_launch_demo(demo, std::filesystem::path(loader_->at(idx).folder).filename().string(),
                            source.origin == "ui");
        return true;
    }
#endif
    const std::string name = loader_->at(idx).manifest.name;
    landing_.log("launch", name);
    landing_.select(idx);
    if (!loader_->check_blueprint(idx)) {
        *why = loader_->at(idx).status_text;
        landing_.log("launch failed", name, *why);
        return false;
    }
    session_->open_for_action();
    const std::string ws_id = workspace_instrument_id(loader_->at(idx));
    if (!ws_id.empty()) {
        request_blueprint_open(ws_id, source);
        return true;
    }
    if (page_ == AppPage::Instrument && !leave_instrument_page()) {
        launch_after_home(loader_->at(idx).manifest.id, source);
        return true;
    }
    if (!blueprint_page_->enter_file(*session_, loader_->at(idx).blueprint_path, why)) {
        landing_.log("launch failed", name, *why);
        return false;
    }
    landing_.log_own("open", blueprint_page_->title(), "blueprint");
    page_ = AppPage::Blueprint;
    glfwSetWindowTitle(window_, app_window_title(blueprint_page_->title()).c_str());
    mark_blueprint_entry(idx);
    return true;
}

void CaliperApp::note_blueprint_open_answers() {
    std::string error;
    bool was_new = false;
    while (blueprint_page_->request_answered(&error, &was_new)) {
        const bool mnist_script = !was_new && std::exchange(mnist_script_open_inflight_, false);
#if CALIPER_WITH_BUILDER
        if (!error.empty() && !was_new &&
            (mnist_script || (demo_open_inflight_ && demo_launch_by_person_ && !pending_demo_run_.empty())))
            demo_launch_without_child_ = error;
#endif
        if (!was_new && (!mnist_script || pending_blueprint_open_.empty())) demo_open_inflight_ = false;
        if (error.empty()) continue;
        landing_.log(was_new ? "new failed" : "launch failed", was_new ? "blueprint.new" : "instrument.open", error);
#if CALIPER_WITH_BUILDER
        if (!was_new) {
            if (mnist_script && blueprint_ui_) {
                // Queue and registry failures use command.*. A stale document
                // returns history.conflict before instrument.open calls the loader.
                const auto code = std::string_view(error).substr(0, error.find(':'));
                if (code.rfind("command.", 0) != 0 && code != caliper_codes::kHistoryConflict)
                    blueprint_ui_->mnist_launch_refused();
            }
            if (!mnist_script || pending_mnist_script_run_) {
                pending_demo_run_.clear();
                pending_mnist_script_run_ = false;
            }
        }
#endif
        if (was_new) {
            new_pending_ = false;
            drop_new_error_ = error;   // a drop that asked for it says why it goes
        }
    }
}

// New Instrument on the workspace page, or a drop with no open blueprint: blueprint.new
// from the ui origin once the session is open, with an id derived from
// the title; note_blueprint_instruments() shows the page in build mode when it
// succeeds.
void CaliperApp::new_blueprint(const std::string& title) {
    session_->open_for_action();
    pending_new_title_ = title.empty() ? std::string("Untitled") : title;
    new_requested_ = true;
    landing_.log("new", pending_new_title_, "blueprint");
}

// Files dropped on the window (GLFW's drop callback, or the hidden input
// driver's drop step, which calls this the same way).
void CaliperApp::on_drop(std::vector<std::string> paths) {
    if (paths.empty()) return;
    if (!caliper_host::BlueprintPage::built()) {
        landing_.log("drop", std::to_string(paths.size()) + (paths.size() == 1 ? " file" : " files"),
                     "the builder is not in this build");
        return;
    }
    // One drop makes one new try of a refused workspace. The frames that wait for it make none.
    if (page_ != AppPage::Instrument) session_->open_for_action();
    pending_drops_.push_back(std::move(paths));
}

// Once per frame: a new blueprint that waits for the session, then the files
// dropped. On the blueprint page they go to its builder (build mode on); on
// the landing the open blueprint's page opens first, or a new blueprint when none
// is open; on the live page a new blueprint, beside the attached session's
// live sources in the builder's Sources, unless the open blueprint has
// unsaved changes, which takes the files as on the landing; the instrument
// page keeps its windows and says so in Activity.
void CaliperApp::note_drops() {
    if (new_requested_ && !new_pending_) {
        if (session_->session()) {
            if (blueprint_page_->request_new(*session_, pending_new_title_)) new_pending_ = true;
            new_requested_ = false;
        } else if (!session_->open_error().empty()) {
            landing_.log("new failed", pending_new_title_, session_->open_error());
            new_requested_ = false;
        }
    }
    if (pending_drops_.empty()) return;
    const std::vector<std::string>& paths = pending_drops_.front();
    const std::string what = paths.size() == 1 ? std::filesystem::path(paths[0]).filename().string()
                                                : std::to_string(paths.size()) + " files";
    if (page_ != AppPage::Instrument) {
        session_->ensure_open();
        if (!session_->open_error().empty()) {
            landing_.log("drop refused", what, session_->open_error());
            pending_drops_.clear();
            return;
        }
    }
    if (page_ == AppPage::Blueprint) {
        if (!session_->session() || blueprint_page_->importing()) return;   // wait
        std::string why;
        if (blueprint_page_->drop_files(*session_, paths, &why)) landing_.log("drop", what, "import");
        else landing_.log("drop refused", what, why);
        pending_drops_.erase(pending_drops_.begin());
        drop_new_asked_ = false;
        return;
    }
    if (page_ == AppPage::Landing || page_ == AppPage::Live) {
        if (!session_->session() || new_requested_ || new_pending_) return;   // wait
        // One new blueprint per drop: when its blueprint.new failed (said in
        // Activity), the drop goes instead of asking again every frame.
        if (drop_new_asked_) {
            landing_.log("drop refused", what,
                         drop_new_error_.empty() ? std::string("no new blueprint was made") : drop_new_error_);
            pending_drops_.clear();
            drop_new_asked_ = false;
            drop_new_error_.clear();
            return;
        }
        const bool into_open = page_ == AppPage::Landing ? caliper_host::BlueprintPage::has_open_blueprint(*session_)
                                                         : caliper_host::BlueprintPage::has_unsaved_blueprint(*session_);
        if (into_open) {
            open_blueprint_page();
            blueprint_page_->set_build_mode(true);
        } else {
            new_blueprint("");
            drop_new_asked_ = true;
        }
        return;
    }
    landing_.log("drop refused", what, "open a blueprint to import files");
    pending_drops_.clear();
    drop_new_asked_ = false;
    drop_new_error_.clear();
}

// Return to the current document without another instrument.open.
void CaliperApp::show_current_blueprint() {
    if (page_ == AppPage::Instrument) {
        open_blueprint_page();  // The library must leave its page between frames.
        return;
    }
    session_->request_page(AppPage::Blueprint, [this] {
        if (page_ != AppPage::Instrument) open_blueprint_page();
    });
}

// The blueprint page, for an instrument.open that succeeded: an instrument's
// page goes first, as Home takes it, between two frames. An attached live
// session stays attached on every page, so that the blueprint's live sources
// keep their data. Opening another blueprint-based instrument while the page
// shows only changes what it shows.
void CaliperApp::open_blueprint_page() {
    demo_open_inflight_ = false;
    if (page_ == AppPage::Instrument && !leave_instrument_page()) {
        after_home_ = [this] { open_blueprint_page(); };
        return;
    }
    blueprint_page_->enter(*session_);   // reads the open blueprint
    if (page_ != AppPage::Blueprint) landing_.log_own("open", blueprint_page_->title(), "blueprint");
    page_ = AppPage::Blueprint;
    glfwSetWindowTitle(window_, app_window_title(blueprint_page_->title()).c_str());
    // The workspace's blueprint-based instrument that the page shows is ACTIVE,
    // also when it already was (an agent's open of the instrument on screen).
    mark_blueprint_entry(workspace_blueprint_entry(blueprint_page_->instrument_id()));
    agent_blueprint_note_.clear();
}

// The blueprint-based instrument the blueprint page shows is ACTIVE while it shows
// it, and READY again after: `idx`, or none for -1. Home returns to its
// row.
void CaliperApp::mark_blueprint_entry(int idx) {
    for (int i = 0; i < loader_->count(); i++) {
        caliper_host::InstrumentEntry& e = loader_->at(i);
        if (e.manifest.kind == caliper_host::InstrumentKind::Blueprint &&
            e.status == caliper_host::InstrumentStatus::Active)
            e.status = caliper_host::InstrumentStatus::Ready;
    }
    blueprint_entry_.clear();
    if (idx < 0 || idx >= loader_->count()) return;
    caliper_host::InstrumentEntry& e = loader_->at(idx);
    e.status = caliper_host::InstrumentStatus::Active;
    e.status_text.clear();
    blueprint_entry_ = e.manifest.id;
    landing_.select(idx);
}

// An agent's blueprint.new, blueprint.open or instrument.open while the person is on
// a library instrument's page: the page stays, Activity and standard error
// say that an instrument was opened and how to get to it, and the page's
// status bar names it until the person leaves the page. The person's own
// opens show the blueprint page as before.
void CaliperApp::note_agent_blueprint() {
    const std::string title = caliper_host::BlueprintPage::open_title(*session_);
    agent_blueprint_note_ = title.empty() ? std::string("an instrument") : title;
    landing_.log("agent opened", agent_blueprint_note_, "Go Home, then open the project");
    // The session worker writes its own lines to standard error, so this line goes through the shared
    // writer, with one write and one mutex for it.
    caliper_host::write_stderr_line("[blueprint] an agent opened " + agent_blueprint_note_ +
                                    "; the instrument's page stays (go Home, then open the project)");
}

// Text editing and popups take Escape before the blueprint selection.
// ImGui can close a popup in NewFrame, so also check the previous frame.
bool CaliperApp::blueprint_escape_pressed() const {
    const bool esc_free =
        !ImGui::GetIO().WantTextInput &&
        !popup_open_prev_ && !agent_settings_open() &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId |
                                         ImGuiPopupFlags_AnyPopupLevel);
    return ImGui::IsKeyPressed(ImGuiKey_Escape, false) && esc_free;
}

// Closes admission for the instance and requests the end of its jobs. False
// while one of them still runs. The end drops the job entries, failed ones
// included, so a failure since the tray last looked is recorded first.
bool CaliperApp::end_jobs(int idx) {
    note_failed_jobs(workspace_events_.jobs());
    return caliper_host::host_job_system().close_owner(loader_->at(idx).jobs);
}

// After the previous draw, close admission for this instance. Keep the
// instance alive across frames until all of its callbacks return.
bool CaliperApp::leave_instrument_page() {
    const int idx = active_instrument_;
    if (!end_jobs(idx)) {
        pending_home_ = true;
        return false;
    }
    pending_home_ = false;
    const std::string left = loader_->at(idx).manifest.name;
    loader_->teardown(idx);
    active_instrument_ = -1;
    agent_blueprint_note_.clear();
    page_ = AppPage::Landing;
    glfwSetWindowTitle(window_, app_window_title().c_str());
    landing_.log_own("home", left);
    return true;
}

// Home from the blueprint page, after the frame that drew it. An attached
// live session stays attached.
void CaliperApp::leave_blueprint_page() {
    const std::string left = blueprint_page_->title();
#if CALIPER_WITH_BUILDER
    home_instrument_title_ = caliper_host::BlueprintPage::open_title(*session_);
#endif
    blueprint_page_->leave();
    mark_blueprint_entry(-1);
    page_ = AppPage::Landing;
    glfwSetWindowTitle(window_, app_window_title().c_str());
    landing_.log_own("home", left);
}

} // namespace caliper_app
