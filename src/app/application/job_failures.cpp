// Report failed jobs to Activity.
// CaliperApp owns the state. The frame thread handles errors within the app.
#include "app/application/application.h"
#include "app/pages/instrument_page.h"
#include "core/jobs/job_system.h"
#include <vector>

// A failed job (JobView::failed) is kept by the tray until the user
// clears finished jobs, and written to Activity once. The job system's
// own entry does not last that long: going Home joins the instrument's jobs
// and drops every entry, and a failed instrument job is what quarantines
// its instrument and sends the host Home. Job ids never repeat.
void CaliperApp::note_failed_jobs(const std::vector<caliper_host::JobSystem::JobView>& views) {
    jobs_tray_.note_failures(views, [this](const caliper_host::JobsTray::Failure& f) {
        landing_.log("job failed", f.label, f.reason);
    });
}
