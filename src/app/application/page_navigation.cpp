// Select the page and route navigation input.
// CaliperApp owns the state. The frame thread handles errors within the app.
#include "app/application/application.h"
#include "app/application/window_title.h"
#include "app/builder/blueprint_page.h"
#include "app/shell/stderr_line.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "runtime/instrument_host/instrument_manifest.h"
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <string>

// Live Page (F5) on the landing (or Enter on the attached session's row of
// F4): the live page of the attached session, which never detached.
void CaliperApp::show_live_page() {
    if (!live_.attached() || page_ != AppPage::Landing) return;
    live_frame_t_ = 0.0;
    page_ = AppPage::Live;
    set_live_title();
}

// The blueprint page, for an instrument.open that succeeded: an instrument's
// page goes first, as Home takes it, between two frames. An attached live
// session stays attached on every page, so that the blueprint's live sources
// keep their data. Opening another blueprint-based instrument while the page
// shows only changes what it shows.
void CaliperApp::open_blueprint_page() {
    demo_open_inflight_ = false;
    if (page_ == AppPage::Instrument) leave_instrument_page(active_instrument_);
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

// The widget agent's settings take Escape while they are open.
bool CaliperApp::agent_settings_open() const {
#if CALIPER_WITH_BUILDER
    return agent_settings_.is_open() ||
           (page_ == AppPage::Landing && agent_settings_.has_first_launch_offer());
#else
    return false;
#endif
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
