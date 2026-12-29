// The frame thread checks optional Python packages through a probe.
// The probe owns its workers. A failed check leaves the feature unavailable.
#pragma once

#if CALIPER_WITH_BUILDER
#include "core/jobs/job_control.h"

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace caliper_app {

// Lightweight non-blocking probe of optional Python features (e.g. "examples")
// against an active runner Python interpreter when it is not the managed
// environment already probed by AgentSettings. All worker threads are joinable
// and joined on completion or shutdown so no thread or child process outlives
// the application.
struct DemoFeatureProbe {
    struct Shared {
        std::mutex m;
        caliper_builder::JobControl control;
        std::atomic<bool> done{false};
        std::map<std::string, bool> installed;
    };

    struct Worker {
        std::shared_ptr<Shared> shared;
        std::thread thread;
    };

    Worker active;
    std::vector<Worker> retired;
    bool probed = false;
    std::string probed_python;
    std::map<std::string, bool> installed;

    DemoFeatureProbe() = default;
    DemoFeatureProbe(const DemoFeatureProbe&) = delete;
    DemoFeatureProbe& operator=(const DemoFeatureProbe&) = delete;
    ~DemoFeatureProbe();
    void reap_retired();
    void cancel_inflight();
    void shutdown();
    void start(const std::string& python_exe);
    bool busy() const;
    void frame();
};

// Each demo selects one interpreter. Demos that use the same interpreter
// share its probe. A negative revision marks the initial unchecked state.
struct DemoPythonState {
    std::map<std::string, DemoFeatureProbe> probes;
    std::map<std::string, std::string> interpreters;
    int revision = -1;
};

} // namespace caliper_app
#endif
