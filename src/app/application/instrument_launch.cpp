// Resolve a launch request and start or restart the instrument.
// CaliperApp owns the state. The frame thread handles errors within the app.
#include "app/application/application.h"
#include "app/api/app_api.h"
#include "app/api/command_gateway.h"
#include "app/api/process_start.h"
#include "app/application/window_title.h"
#include "app/builder/app_session.h"
#include "app/builder/blueprint_page.h"
#include "app/pages/instrument_page.h"
#include "protocol/caliper_codes.gen.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "runtime/instrument_host/instrument_manifest.h"
#include "runtime/ui/ui_recovery.h"
#include <GLFW/glfw3.h>
#include <filesystem>
#include <string>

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
    if (ws_id.empty()) {
        launch_instrument(idx);
        return;
    }
    save_prompt_.ask(
        "open " + a.manifest.name,
        [this, id = a.manifest.id] {
            const int i = loader_->find(id);
            if (i >= 0) launch_instrument(i);
        },
        ws_id, [this] { open_blueprint_page(); });
}

// `origin`: who asked, "ui" for the person (and CALIPER_AUTOLAUNCH, the
// person's own setting), else the app.launch's or the API token's.
caliper_host::LaunchOutcome CaliperApp::launch_by_id(const std::string& id, const caliper_api::CommandSource& source) {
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
    return caliper_host::launch_library(*loader_, i, page_ == AppPage::Instrument && active_instrument_ == i, [&] {
        if (page_ == AppPage::Instrument) leave_instrument_page(active_instrument_);
        else if (page_ == AppPage::Live) leave_live_page();
        else if (page_ == AppPage::Blueprint) leave_blueprint_page();
        launch_instrument(i);
        return page_ == AppPage::Instrument && active_instrument_ == i;
    });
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
    // initialize() runs inside the landing's frame, after its windows
    // have ended: checkpointed like frame(), in case it throws mid-UI.
    const auto ui_checkpoint = caliper_host::UiCheckpoint::store();
    if (loader_->launch(idx, caliper_host::instrument_host_proto())) {
        enter_instrument(idx);
    } else {
        ui_checkpoint.recover();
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
    const auto ui_checkpoint = caliper_host::UiCheckpoint::store();
    if (loader_->restart(idx, caliper_host::instrument_host_proto())) {
        enter_instrument(idx);
    } else {
        ui_checkpoint.recover();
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
