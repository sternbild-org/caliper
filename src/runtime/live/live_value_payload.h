// A series or histogram owns its samples on the frame thread. An unreadable
// tensor reports a reason and leaves the previous values intact.
#pragma once

#include "caliper/live_views.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace caliper_live_views {

class ValuePayload {
public:
    // The step axis and its values belong to the same completed snapshot.
    struct Axis {
        int64_t from;
        std::vector<int64_t> steps;
    };
    bool apply_series(const CaliperLiveSnapshot& s, std::string* why, const Axis* axis = nullptr);
    const std::optional<Axis>& axis() const { return coordinates; }
    int64_t step(size_t i) const { return coordinates ? coordinates->steps[i] : int64_t(first + i); }
    size_t nearest(double x) const;  // requires a nonempty series
    bool apply_histogram(const CaliperLiveSnapshot& s, std::string* why);
    void clear() { values.clear(); coordinates.reset(); }

    const std::vector<float>& samples() const { return values; }
    uint64_t start() const { return first; }
    float low() const { return lo; }
    float high() const { return hi; }

private:
    std::vector<float> values;
    std::optional<Axis> coordinates;
    uint64_t first = 0;
    float lo = 0.0f, hi = 1.0f;
};

}  // namespace caliper_live_views
