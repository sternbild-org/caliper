// LoadProgress combines the progress of individual stages into a report for one load.
#pragma once

#include <core/source_gate.h>

#include <array>
#include <chrono>
#include <numeric>
#include <string_view>

namespace caliper_host {

struct LoadSurface {
    std::string title;
    std::string detail;
    double fill = 0;
    double elapsed = 0;
    bool activity = false;
    bool stopped = false;
    bool can_evaluate = false;
    bool show_elapsed = true;
    std::optional<double> stage_fraction = {};
};

inline std::optional<LoadSurface> run_action(std::string_view state) {
    const auto text = caliper::run_state_text(state);
    if (!text) return {};
    return LoadSurface{text->title, text->detail, 0, 0, false, true, state == "paused" || state == "finished"};
}

class LoadProgress {
public:
    using Clock = std::chrono::steady_clock;
    using Durations = std::array<double, static_cast<size_t>(caliper::LoadStageId::count)>;

    explicit LoadProgress(const Durations& previous = {}) : weights_(previous) {}

    LoadSurface report(const caliper::LoadStage& stage, Clock::time_point now = Clock::now()) {
        const auto id = static_cast<size_t>(stage.id);
        if (active_ != id) {
            account(now);
            active_ = id;
            start_ = now;
        }
        const auto fraction = stage.fraction();
        bool activity = !fraction || *fraction == 0;
        if (fraction) {
            fractions_[id] = std::max(fractions_[id], *fraction);
            const double total = std::accumulate(weights_.begin(), weights_.end(), 0.0);
            // A stage absent from the last load has only its own measured fraction.
            const double measured = weights_[id] > 0
                ? std::inner_product(weights_.begin(), weights_.end(), fractions_.begin(), 0.0) / total
                : *fraction;
            activity |= measured <= fill_;
            fill_ = std::max(fill_, measured);
        }
        return {"View Loading", stage.description(), fill_, std::chrono::duration<double>(now - start_).count(),
                activity, false, false, true, fraction};
    }

    Durations finish(Clock::time_point now = Clock::now()) {
        suspend(now);
        return durations_;
    }

    void suspend(Clock::time_point now = Clock::now()) {
        account(now);
        active_.reset();
    }

private:
    void account(Clock::time_point now) {
        if (active_) durations_[*active_] += std::chrono::duration<double>(now - start_).count();
    }

    Durations weights_{}, durations_{}, fractions_{};
    std::optional<size_t> active_;
    Clock::time_point start_{};
    double fill_ = 0;
};

}  // namespace caliper_host
