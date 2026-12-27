// RenderOwner runs canvas tasks and draws periodic frames on one thread.
// Core owns the UI contexts and receives task exceptions through futures.
// The owner records periodic errors under the shared mutex.
#pragma once

#include "heartbeat_panel.h"
#include "protocol/base/thread_safety.h"
#include <caliper/embed.h>

#include <imgui.h>
#include <implot.h>
#include <implot3d.h>
#include <nanobind/nanobind.h>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace caliper_py {

class LogRing;
class SnapshotApply;
class SnapshotSlots;

// The core owns the UI contexts. Each frame thread needs its own bindings.
struct UiContexts {
    ImGuiContext* imgui = nullptr;
    ImPlotContext* implot = nullptr;
    ImPlot3DContext* implot3d = nullptr;

    static UiContexts current();

    void bind() const;
};

struct ScopedUiContexts {
    UiContexts saved = UiContexts::current();

    explicit ScopedUiContexts(const UiContexts& contexts);
    ~ScopedUiContexts();

    ScopedUiContexts(const ScopedUiContexts&) = delete;
    ScopedUiContexts& operator=(const ScopedUiContexts&) = delete;
};

// Core owns the mutex, log, slots and range state. It joins the thread
// before shutdown, which ends the loan of the canvas and its contexts.
class RenderOwner {
public:
    RenderOwner(std::mutex& mutex, LogRing& log, SnapshotSlots& slots, SnapshotApply& apply);

    void start_periodic(CaliperCore* core, UiContexts contexts, double fps, bool heartbeat);

    bool rendering() const { return rendering_.load(); }

    nanobind::dict render_stats(bool reset);

    // Python holds the GIL through startup and join. No caller can start a
    // second owner or submit after the final drain. The loop never needs the
    // GIL, and both waits leave mu_ available to the owner.
    void start_owner(CaliperCore* core, UiContexts contexts, bool periodic);

    void join_owner();

    bool is_current() const;

    bool joinable() const { return render_.joinable(); }

    void submit(std::function<void()> task);

    void enqueue_input(const CaliperInputEvent& ev);

    void clear_input_locked() CALIPER_REQUIRES(mu_);

private:
    // Bounded sample buffer (telemetry).
    struct Samples {
        std::vector<double> v;
        size_t cap = 1 << 16;
        void push(double x);
    };

    void record_error(const std::string& e);

    void render_main(CaliperCore* core, const UiContexts& ui, bool periodic);

    std::mutex& mu_;
    LogRing& log_;
    SnapshotSlots& slots_;
    SnapshotApply& apply_;

    // The GIL protects owner changes. Startup publishes render_id_ under mu_.
    // The loop owns the heartbeat and frame index. mu_ protects shared queues and stats.
    std::thread render_;
    std::thread::id render_id_;
    std::atomic<bool> rendering_{false};
    std::condition_variable cv_;
    bool stop_ CALIPER_GUARDED_BY(mu_) = false;
    double fps_ = 60.0;
    bool heartbeat_ = false;
    std::vector<CaliperInputEvent> input_q_ CALIPER_GUARDED_BY(mu_);
    std::deque<std::function<void()>> tasks_ CALIPER_GUARDED_BY(mu_);
    uint64_t frames_ CALIPER_GUARDED_BY(mu_) = 0;
    uint64_t errors_ CALIPER_GUARDED_BY(mu_) = 0;
    uint64_t events_applied_ CALIPER_GUARDED_BY(mu_) = 0;
    double max_gap_ms_ CALIPER_GUARDED_BY(mu_) = 0.0;
    std::string last_render_error_ CALIPER_GUARDED_BY(mu_);
    Samples latency_ms_ CALIPER_GUARDED_BY(mu_);
    Samples tick_ms_ CALIPER_GUARDED_BY(mu_);
    Samples gap_ms_ CALIPER_GUARDED_BY(mu_);
    HeartbeatPanel heartbeat_panel_;
    uint64_t frames_seen_ = 0;
};

}  // namespace caliper_py
