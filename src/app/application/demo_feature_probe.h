// Check optional packages in the Python environment of a demo.
// The probe owns its workers. A failed check leaves the feature unavailable.
#pragma once

#if CALIPER_WITH_BUILDER
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

bool paths_refer_same(const std::string& a, const std::string& b);

// Lightweight non-blocking probe of optional Python features (e.g. "examples")
// against an active runner Python interpreter when it is not the managed
// environment already probed by AgentSettings. All worker threads are joinable
// and joined on completion or shutdown so no thread or child process outlives
// the application.
struct DemoFeatureProbe {
    struct Shared {
        std::mutex m;
        std::atomic<bool> cancel{false};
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
#endif
