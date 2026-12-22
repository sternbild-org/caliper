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

    std::vector<JobSystem::JobView> jobs() const {
        auto& system = host_job_system();
#if CALIPER_WITH_BUILDER
        using caliper_builder::JobState;
        // Reap thread handles separately. Only the event stream supplies
        // tray data, including jobs that ended between frames.
        system.reap_finished();
        const auto snapshot = ring->snapshot({{caliper_builder::EventKind::job}, {}});
        std::vector<JobSystem::JobView> views;
        for (const auto& event : snapshot.events) {
            auto job = event.fields.get<caliper_builder::JobEvent>();
            const bool failed = job.state == JobState::Failed;
            const bool cancelled = job.state == JobState::Cancelled;
            views.push_back({job.job, std::move(job.label), job.progress, std::move(failed ? job.reason : job.message),
                             !failed && !cancelled && job.state != JobState::Done, failed, cancelled});
        }
        JobSystem::order_views(views);
        return views;
#else
        // A build without a command layer has no session event stream.
        return system.views();
#endif
    }
};

}  // namespace caliper_host
