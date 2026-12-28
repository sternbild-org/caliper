// A series or histogram owns its samples on the frame thread. An unreadable
// tensor reports a reason and leaves the previous values intact.
#pragma once

#include "caliper/live_views.h"

#include <cstdint>
#include <string>
#include <vector>

namespace caliper_live_views {

class ValuePayload {
public:
    bool apply_series(const CaliperLiveSnapshot& s, std::string* why);
    bool apply_histogram(const CaliperLiveSnapshot& s, std::string* why);
    void clear() { values.clear(); }

    const std::vector<float>& samples() const { return values; }
    uint64_t start() const { return first; }
    float low() const { return lo; }
    float high() const { return hi; }

private:
    std::vector<float> values;
    uint64_t first = 0;
    float lo = 0.0f, hi = 1.0f;
};

}  // namespace caliper_live_views
