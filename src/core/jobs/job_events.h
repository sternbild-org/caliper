#pragma once
// The job event interfaces let workers publish status updates for each job.
// A job owns its published record for exactly its lifetime in the tray.
// The command layer supplies the record implementation, but a build can omit
// that layer. A worker can report from any thread or outlive the ring.
#include "core/events_gen.h"
#include <memory>
#include <atomic>

namespace caliper_builder {

// The tray combines host, child and command jobs. IDs must stay distinct
// across those owners, and zero means the submission has no ID.
inline std::uint64_t next_job_id() {
    static std::atomic<std::uint64_t> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}

class JobPublication {
public:
    virtual ~JobPublication() = default;
    virtual void report(const JobEvent& job) = 0;
};

class JobEventSink {
public:
    virtual ~JobEventSink() = default;
    virtual std::unique_ptr<JobPublication> track_job() = 0;
};

}  // namespace caliper_builder
