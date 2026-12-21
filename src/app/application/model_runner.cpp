// Bind the model runner to the session and release it at shutdown.
// CaliperApp owns the state. The frame thread handles errors within the app.
#include "app/application/application.h"
#if CALIPER_WITH_BUILDER
#include "app/shell/stderr_line.h"
#include "app/shell/stream_attach.h"
#include "core/catalog/catalog_entry.h"
#include "core/error.h"
#include "core/runner/model_runner.h"
#include "core/session/session.h"
#include <string>
#endif

#if CALIPER_WITH_BUILDER
// The model runner between two frames (design/hosted-runs.md): once the
// session is adopted, its run sources join the catalog and the data
// sources and its runner events go to the session's ring; then a managed
// run that became ready, or that a run command named, is attached.
void CaliperApp::frame_runner() {
    if (!runner_) return;
    if (!runner_session_) {
        caliper_builder::Session* s = session_->session();
        if (s && !session_->worker_busy()) {
            const caliper_builder::Error e = s->catalog().add_provider("runs", runner_->catalog_provider());
            if (!e.ok()) caliper_host::StderrLine() << "[session] run sources: " << e.message;
            s->data_sources().set(caliper_builder::CatalogKind::run, runner_->data_source());
            runner_->set_event_sink(&s->events());
            runner_session_ = s;
        }
    }
    const std::string next = providers_.next_run(*runner_, live_, live_url_);
    if (next.empty()) return;
    attach_stream(caliper_host::StreamAttachRequest{next, caliper_host::StreamAttachIntent::Managed});
}

// Before the session closes: the session lets go of the runner, and the
// runner ends every child by its process id, so that none outlives the app.
void CaliperApp::close_runner() {
    demo_runs_cache_.clear();
    if (!runner_) return;
    if (runner_session_ && runner_session_ == session_->session()) {
        runner_session_->catalog().remove_provider("runs");
        runner_session_->data_sources().set(caliper_builder::CatalogKind::run, nullptr);
    }
    runner_->set_event_sink(nullptr);
    runner_session_ = nullptr;
    session_->set_model_runner(nullptr);
    runner_->set_app_control(nullptr);
    runner_->shutdown();
    runner_.reset();
}
#endif
