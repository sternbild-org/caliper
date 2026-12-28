// Bind the canvas on the render thread and drain its tasks before shutdown.
#include "render_owner.h"

#include "log_ring.h"
#include "snapshot_apply.h"
#include "snapshot_slots.h"
#include "window_probes.h"

#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>

#import <QuartzCore/QuartzCore.h>
#include <algorithm>
#include <chrono>
#include <pthread.h>
#include <signal.h>
#include <stdexcept>
#include <utility>

namespace caliper_py {
namespace nb = nanobind;

UiContexts UiContexts::current() {
    return {ImGui::GetCurrentContext(), ImPlot::GetCurrentContext(),
            ImPlot3D::GetCurrentContext()};
}

void UiContexts::bind() const {
    ImGui::SetCurrentContext(imgui);
    ImPlot::SetCurrentContext(implot);
    ImPlot3D::SetCurrentContext(implot3d);
}

ScopedUiContexts::ScopedUiContexts(const UiContexts& contexts) {
    contexts.bind();
}

ScopedUiContexts::~ScopedUiContexts() {
    saved.bind();
}

RenderOwner::RenderOwner(std::mutex& mutex, LogRing& log, SnapshotSlots& slots, SnapshotApply& apply)
    : mu_(mutex), log_(log), slots_(slots), apply_(apply) {}

void RenderOwner::start_periodic(CaliperCore* core, UiContexts contexts, double fps, bool heartbeat) {
    if (rendering()) throw std::runtime_error("the render thread is already running");
    if (!(fps > 0 && fps <= 1000)) throw std::invalid_argument("fps must be in (0, 1000]");
    // An earlier synchronous call may already own the contexts. Keep its slot claims.
    join_owner();
    fps_ = fps;
    heartbeat_ = heartbeat;
    start_owner(core, contexts, true);
}

nb::dict RenderOwner::render_stats(bool reset) {
    nb::dict d;
    std::vector<double> lat, tick, gap;
    {
        std::lock_guard<std::mutex> lk(mu_);
        d["running"] = rendering();  // Only periodic draws run without a request.
        d["fps"] = fps_;
        d["frames"] = frames_;
        const auto counts = slots_.counts_locked();
        d["published"] = counts.published;
        d["superseded"] = counts.superseded;
        d["drawn"] = counts.drawn;
        d["deferred_takes"] = counts.deferred_takes;
        d["errors"] = errors_;
        d["stats_unreadable"] = apply_.unreadable_locked();
        d["nonfinite_range"] = apply_.nonfinite_locked();
        d["queued"] = counts.queued;
        d["last_error"] = last_render_error_;
        d["max_frame_gap_ms"] = max_gap_ms_;
        d["events_applied"] = events_applied_;
        d["heatmap_live_apply"] = apply_.heatmap_live_apply();
        lat = latency_ms_.v;
        tick = tick_ms_.v;
        gap = gap_ms_.v;
        if (reset) {
            latency_ms_.v.clear(); tick_ms_.v.clear(); gap_ms_.v.clear();
            max_gap_ms_ = 0; frames_ = 0;
            errors_ = events_applied_ = 0;
            apply_.reset_counts_locked();
            slots_.reset_counts_locked();
        }
    }
    d["latency_ms"] = lat;      // snapshot taken -> first frame drawn with it
    d["tick_ms"] = tick;        // render-thread CPU time per tick
    d["frame_gap_ms"] = gap;    // time between consecutive rendered frames
    return d;
}

void RenderOwner::start_owner(CaliperCore* core, UiContexts contexts, bool periodic) {
    stop_ = false;
    render_ = std::thread([this, core, contexts, periodic] {
        render_main(core, contexts, periodic);
    });
    std::unique_lock<std::mutex> lk(mu_);
    cv_.wait(lk, [&] { return render_id_ != std::thread::id{}; });
}

void RenderOwner::join_owner() {
    if (!render_.joinable()) return;
    {
        std::lock_guard<std::mutex> lk(mu_);
        stop_ = true;
    }
    cv_.notify_all();
    render_.join();
    render_id_ = {};
    rendering_.store(false);
}

bool RenderOwner::is_current() const {
    return std::this_thread::get_id() == render_id_;
}

void RenderOwner::submit(std::function<void()> task) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        tasks_.emplace_back(std::move(task));
    }
    cv_.notify_all();
}

void RenderOwner::enqueue_input(const CaliperInputEvent& ev) {
    std::lock_guard<std::mutex> lk(mu_);
    input_q_.push_back(ev);
}

void RenderOwner::clear_input_locked() {
    input_q_.clear();
}

void RenderOwner::Samples::push(double x) {
    if (v.size() < cap) v.push_back(x);
}

void RenderOwner::record_error(const std::string& e) {
    std::lock_guard<std::mutex> lk(mu_);
    ++errors_;
    if (e != last_render_error_) log_.push(2, e.c_str());
    last_render_error_ = e;
}

void RenderOwner::render_main(CaliperCore* core, const UiContexts& ui, bool periodic) {
    // Bind before startup reports ready. Keep the bindings through the
    // final queued tasks, then restore this thread's previous bindings.
    ScopedUiContexts contexts(ui);
    pthread_setname_np("caliper.render");
    // Leave process-directed signals (SIGINT, SIGALRM, ...) to the main
    // thread, where Python runs its handlers.
    sigset_t all;
    sigfillset(&all);
    pthread_sigmask(SIG_BLOCK, &all, nullptr);
    {
        std::lock_guard<std::mutex> lk(mu_);
        render_id_ = std::this_thread::get_id();
        rendering_.store(periodic);
    }
    cv_.notify_all();

    using clk = std::chrono::steady_clock;
    // Fixed ticks at `fps`. Drawing a snapshot as soon as it is published
    // (frames above the display rate) was measured to RAISE latency: the
    // frame then blocks in -nextDrawable at the display's vsync after the
    // snapshot was already taken.
    const auto period = std::chrono::nanoseconds((int64_t)(1e9 / fps_));
    auto next = clk::now();
    uint64_t last_frame_ns = 0;
    std::deque<std::function<void()>> tasks;
    std::vector<LiveSnap> draw;
    std::vector<CaliperInputEvent> events;

    for (;;) {
        bool tick = false, stopping = false;
        {
            std::unique_lock<std::mutex> lk(mu_);
            auto ready = [&] { return stop_ || !tasks_.empty(); };
            if (periodic) cv_.wait_until(lk, next, ready);
            else cv_.wait(lk, ready);
            tasks.swap(tasks_);
            stopping = stop_;
            tick = periodic && !stopping && clk::now() >= next;
        }
        for (auto& t : tasks) t();
        tasks.clear();
        if (stopping) break;
        if (!tick) continue;

        const uint64_t t_tick = mono_ns();
        next += period;
        if (next < clk::now()) next = clk::now() + period;   // no burst after a stall
        @autoreleasepool {
            slots_.settle_prev_claims(core);
            {
                // Take the newest snapshot per view whose previous payload's
                // read retired; from here until the view leaves it the
                // producer must not rewrite that slot.
                std::lock_guard<std::mutex> lk(mu_);
                slots_.take_locked(draw);
                events.swap(input_q_);
            }
            if (!events.empty()) {
                // Resize touches the CAMetalLayer: explicit transaction off
                // the main thread.
                [CATransaction begin];
                for (auto& ev : events) caliper_core_event(core, &ev);
                [CATransaction commit];
            }
            size_t ok_count = 0;
            std::vector<uint64_t> stamps;
            for (auto& s : draw) {
                std::string err;
                const bool ok = apply_.apply(core, s, slots_, err);
                if (ok) {
                    ++ok_count;
                    stamps.push_back(s.stamp_ns);
                } else {
                    record_error(err);
                }
            }
            draw.clear();   // Releases the snapshots' shared pointers to the device segments.
            if (heartbeat_ && !heartbeat_panel_.update(core, frames_seen_))
                record_error(caliper_core_last_error(core));
            caliper_core_frame(core);
            const uint64_t t_done = mono_ns();
            ++frames_seen_;
            std::lock_guard<std::mutex> lk(mu_);
            ++frames_;
            slots_.drawn_locked(ok_count);
            events_applied_ += events.size();
            tick_ms_.push((t_done - t_tick) * 1e-6);
            if (last_frame_ns) {
                const double gap = (t_done - last_frame_ns) * 1e-6;
                gap_ms_.push(gap);
                max_gap_ms_ = std::max(max_gap_ms_, gap);
            }
            for (uint64_t st : stamps)
                if (st && t_done > st) latency_ms_.push((t_done - st) * 1e-6);
            last_frame_ns = t_done;
        }
        events.clear();
    }
}

}  // namespace caliper_py
