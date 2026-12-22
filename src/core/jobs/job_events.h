#pragma once
// A job owns its published record for exactly its lifetime in the tray.
// The host also builds without the command layer, which supplies the record
// implementation. A worker can report from any thread or outlive the ring.
#include "core/events_gen.h"
#include <memory>

namespace caliper_builder {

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
