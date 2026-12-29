#pragma once
// The frame thread owns intervals, update counts and reports. Completion
// handlers retain only the shared GPU samples. Unknown durations add no sample.
#include "runtime/renderer/host_renderer.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace caliper_host {

class FrameStatistics {
    using Stats = HostRenderer::FrameStats;
    using Clock = std::chrono::steady_clock;
    using Series = std::vector<float>;

    struct Frames {
        Series intervals;
        std::map<std::string, uint64_t> updates;
        uint64_t count = 0;
    };

    struct GpuSamples {
        Series update, draw, frame;
    };

public:
    enum class GpuKind { update, draw, frame };

    class GpuTimes {
    public:
        explicit GpuTimes(size_t run_cap) : run_cap_(run_cap) {}

        void record(GpuKind kind, double ms, uint32_t submits, uint64_t window_id) {
            if (!(ms > 0.0) || submits == 0) return;
            // The graphics layer supplies the total and the number of completed draws.
            const float each = static_cast<float>(ms / submits);
            std::lock_guard<std::mutex> lock(mu_);
            auto& run = series(run_, kind);
            // An earlier submission can finish after the reader reset its window.
            if (window_id == window_id_) {
                auto& window = series(window_, kind);
                window.insert(window.end(), submits, each);
            }
            run.insert(run.end(), std::min<size_t>(submits, run_cap_ - run.size()), each);
        }

        // Only the frame thread takes a sample or resets the window.
        uint64_t window_id() const { return window_id_; }

        GpuSamples window(bool reset) {
            std::lock_guard<std::mutex> lock(mu_);
            if (!reset) return window_;
            ++window_id_;
            return std::exchange(window_, {});
        }

        GpuSamples run() {
            std::lock_guard<std::mutex> lock(mu_);
            return run_;
        }

    private:
        static Series& series(GpuSamples& s, GpuKind kind) {
            return kind == GpuKind::update ? s.update : kind == GpuKind::draw ? s.draw : s.frame;
        }

        const size_t run_cap_;
        std::mutex mu_;
        GpuSamples window_, run_;
        uint64_t window_id_ = 0;
    };

    // The adapter holds this value beside the submission until its completion.
    // A device callback can outlive the renderer and still owns its samples.
    struct Sample {
        std::shared_ptr<GpuTimes> times;
        GpuKind kind{};
        uint64_t window = 0;

        void complete(double ms, uint32_t submits = 1) const {
            if (times) times->record(kind, ms, submits, window);
        }
    };

    // At 60 Hz the run summary retains about 4.8 hours of frame intervals.
    static constexpr size_t kStatsRunCap = size_t(1) << 20;

    explicit FrameStatistics(bool enabled, size_t run_cap = kStatsRunCap)
        : gpu_(enabled ? std::make_shared<GpuTimes>(run_cap) : nullptr), run_cap_(run_cap) {}

    bool enabled() const { return bool(gpu_); }

    Sample sample(GpuKind kind) const {
        return {gpu_, kind, gpu_ ? gpu_->window_id() : 0};
    }

    void draw(double ms, uint32_t submits) {
        sample(GpuKind::draw).complete(ms, submits);
    }

    void update(const char* path) {
        if (!gpu_ || !path) return;
        ++window_.updates[path];
        ++run_.updates[path];
    }

    void end_frame() {
        if (!gpu_) return;
        const auto now = Clock::now();
        if (last_frame_ != Clock::time_point{}) {
            const float ms = std::chrono::duration<float, std::milli>(now - last_frame_).count();
            window_.intervals.push_back(ms);
            if (run_.intervals.size() < run_cap_) run_.intervals.push_back(ms);
        }
        last_frame_ = now;
        ++window_.count;
        ++run_.count;
    }

    bool snapshot(Stats* out, bool reset) {
        if (!gpu_ || !out) return false;
        *out = summarize(window_, gpu_->window(reset));
        // The next interval still starts at the last frame end before the reset.
        if (reset) window_ = {};
        return true;
    }

    void print(const char* backend, HostRenderer::CopyCount copies) {
        if (!gpu_ || printed_) return;
        printed_ = true;
        const auto s = summarize(run_, gpu_->run());
        std::string updates;
        for (const auto& [path, count] : s.updates)
            updates += " " + path + " " + std::to_string(count);
        std::fprintf(stderr,
                     "[%s] stats: %llu frames, ms p50 %.2f p99 %.2f max %.2f; updates%s; "
                     "gpu ms update p50 %.3f p99 %.3f max %.3f (%llu), view draw p50 %.3f p99 %.3f "
                     "max %.3f (%llu), frame p50 %.3f p99 %.3f max %.3f (%llu); copies %llu (%llu bytes)\n",
                     backend, (unsigned long long)s.frames, s.frame_ms_p50, s.frame_ms_p99, s.frame_ms_max,
                     updates.empty() ? " none" : updates.c_str(),
                     s.update_gpu_ms_p50, s.update_gpu_ms_p99, s.update_gpu_ms_max, (unsigned long long)s.update_gpu_n,
                     s.draw_gpu_ms_p50, s.draw_gpu_ms_p99, s.draw_gpu_ms_max, (unsigned long long)s.draw_gpu_n,
                     s.frame_gpu_ms_p50, s.frame_gpu_ms_p99, s.frame_gpu_ms_max, (unsigned long long)s.frame_gpu_n,
                     (unsigned long long)copies.copies, (unsigned long long)copies.bytes);
    }

private:
    static uint64_t fill(Series v, double& p50, double& p99, double& maximum) {
        if (v.empty()) return 0;
        std::sort(v.begin(), v.end());
        const auto at = [&](double q) { return v[static_cast<size_t>(q * (v.size() - 1))]; };
        p50 = at(0.5);
        p99 = at(0.99);
        maximum = v.back();
        return v.size();
    }

    static Stats summarize(const Frames& frames, GpuSamples gpu) {
        Stats s{};
        s.frames = frames.count;
        s.updates.assign(frames.updates.begin(), frames.updates.end());
        fill(frames.intervals, s.frame_ms_p50, s.frame_ms_p99, s.frame_ms_max);
        s.update_gpu_n = fill(std::move(gpu.update), s.update_gpu_ms_p50, s.update_gpu_ms_p99, s.update_gpu_ms_max);
        s.draw_gpu_n = fill(std::move(gpu.draw), s.draw_gpu_ms_p50, s.draw_gpu_ms_p99, s.draw_gpu_ms_max);
        s.frame_gpu_n = fill(std::move(gpu.frame), s.frame_gpu_ms_p50, s.frame_gpu_ms_p99, s.frame_gpu_ms_max);
        return s;
    }

    const std::shared_ptr<GpuTimes> gpu_;
    const size_t run_cap_;
    Frames window_, run_;
    Clock::time_point last_frame_{};
    bool printed_ = false;
};

// Native renderers share the opt-in switch and the reader used by the embed core.
class StatisticsRenderer : public HostRenderer {
public:
    bool frame_stats(FrameStats* out, bool reset_window) override {
        if (!out || !stats_.enabled()) return false;
        poll_frame_stats();
        return stats_.snapshot(out, reset_window);
    }

protected:
    explicit StatisticsRenderer(bool enabled = false)
        : stats_(enabled || std::getenv(caliper_env::kMetalStats) != nullptr) {}

    virtual void poll_frame_stats() {}
    FrameStatistics stats_;
};

} // namespace caliper_host
