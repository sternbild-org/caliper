// Release page resources on return to the start screen.
// CaliperApp owns the state. The frame thread handles errors within the app.
#include "app/application/application.h"
#include "app/application/window_title.h"
#include "app/builder/blueprint_page.h"
#include "core/jobs/job_system.h"
#include "runtime/instrument_host/host_services.h"
#include <GLFW/glfw3.h>
#include <string>

// The instrument page's teardown, run only after the frame that drew the
// instrument has been rendered. Order: hard-join workers (they reference
// instrument state and the instrument's own cleanup wait is a timeout,
// not a join), tear the instrument down, then return to the landing page
// (it reads statuses live, so nothing to refresh).
void CaliperApp::leave_instrument_page(int idx) {
    const std::string left = loader_->at(idx).manifest.name;
    // Joining drops every job entry, failed ones included, so a
    // failure since the tray last looked is recorded first.
    note_failed_jobs(caliper_host::host_job_system().views());
    caliper_host::host_job_system().cancel_all_and_join();
    loader_->teardown(idx);
    active_instrument_ = -1;
    agent_blueprint_note_.clear();
    page_ = AppPage::Landing;
    glfwSetWindowTitle(window_, app_window_title().c_str());
    landing_.log_own("home", left);
}

// Home from the live page, after the frame that drew its views. The
// session stays attached, its views polled for the catalog's live
// sources, until the person detaches it (Detach on the live page) or
// attaches another; Live Page (F5) on the landing comes back to it.
void CaliperApp::leave_live_page() {
    page_ = AppPage::Landing;
    glfwSetWindowTitle(window_, app_window_title().c_str());
    landing_.log_own("home", live_script_);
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
