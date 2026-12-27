#pragma once
// The rate at which a run makes steps, from the newest arrivals of its step. The app computes it one time for each frame,
// with the step (LoadingRun), and gives it to each window. A window that counted its own arrivals would show another rate.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>

namespace caliper_host {

class StepRate {
public:
    using Clock = std::chrono::steady_clock;

    // The steps for each second, without a value before the second arrival. `stepping` is false for a run that stands,
    // and then the stretch of the arrivals ends: the time of a pause is no part of a rate.
    std::optional<double> update(bool stepping, std::optional<std::int64_t> step, Clock::time_point now) {
        const bool new_run = last_ && step && *step < *last_;
        if (!stepping || !step || new_run) arrivals_.clear();
        if (stepping && step && step != last_) {
            if (arrivals_.size() == kArrivals) arrivals_.pop_front();
            arrivals_.push_back({now, *step});
        }
        last_ = step;
        if (arrivals_.size() < 2) return std::nullopt;
        const auto &first = arrivals_.front(), &newest = arrivals_.back();
        const double seconds = std::chrono::duration<double>(newest.at - first.at).count();
        if (seconds <= 0.0) return std::nullopt;
        return static_cast<double>(newest.step - first.step) / seconds;
    }

private:
    // Two arrivals alone give a number that jumps with each display frame. A longer stretch shows a change of the rate
    // later.
    static constexpr std::size_t kArrivals = 32;
    struct Arrival {
        Clock::time_point at;
        std::int64_t step;
    };
    std::deque<Arrival> arrivals_;
    std::optional<std::int64_t> last_;
};

}  // namespace caliper_host
