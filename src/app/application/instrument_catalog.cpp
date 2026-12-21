// Discover instruments and refresh their catalog entries.
// CaliperApp owns the state. The frame thread handles errors within the app.
#include "app/application/application.h"
#include "cli/cli.h"
#include "protocol/base/app_paths.h"
#include "protocol/env_gen.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "runtime/instrument_host/instrument_manifest.h"
#include "runtime/instrument_process/surface.h"
#include <cstdint>
#include <cstdlib>
#include <string>
#include <utility>
#if CALIPER_WITH_BUILDER
#include "app/builder/demo_files.h"
#include "app/shell/demo_workspace.h"
#include "core/jobs/job_system.h"
#include "runtime/instrument_host/host_services.h"
#include <caliper/services/jobs_v1.h>
#include <iostream>
#include <memory>
#endif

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
