#pragma once
// The frame thread owns the workspace ring and projects its job events into
// the tray. A session borrows the ring and can fail to open.
#include "core/jobs/job_system.h"
#include "runtime/instrument_host/host_services.h"
#if CALIPER_WITH_BUILDER
#include "core/events_json.gen.h"
#include "core/session/events.h"
#endif

namespace caliper_host {

struct WorkspaceEvents {
#if CALIPER_WITH_BUILDER
    std::shared_ptr<caliper_builder::EventRing> ring;
    ~WorkspaceEvents() { if (ring) ring->close(); }
#endif

    void start() {
#if CALIPER_WITH_BUILDER
        // The initial instrument scan can submit work before the first
        // command. Each workspace needs its own ring to isolate its results.
        if (ring) ring->close();
        ring = std::make_shared<caliper_builder::EventRing>();
        host_job_system().set_events(ring);
#endif
    }

#if CALIPER_WITH_BUILDER
    std::vector<JobSystem::JobView> jobs(std::shared_ptr<const std::vector<caliper_builder::JobEvent>> tray = {}) const {
        using caliper_builder::JobState;
        host_job_system().reap_finished();
        // Host jobs also run before a session opens and during teardown.
        if (!tray) tray = ring->job_snapshot();
        std::vector<JobSystem::JobView> views;
        views.reserve(tray->size());
        for (const auto& job : *tray) {
            const bool failed = job.state == JobState::Failed;
            const bool cancelled = job.state == JobState::Cancelled;
            views.push_back({job.job, job.label, job.progress, failed ? job.reason : job.message,
                             !failed && !cancelled && job.state != JobState::Done, failed, cancelled});
        }
        JobSystem::order_views(views);
        return views;
    }
#else
    std::vector<JobSystem::JobView> jobs() const { return host_job_system().views(); }
#endif
};

}  // namespace caliper_host
