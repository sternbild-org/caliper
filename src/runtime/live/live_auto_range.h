// The frame thread keeps one range per panel. Invalid fixed limits or missing
// statistics fail a typed apply. A source snapshot can omit statistics.
#pragma once

#include "caliper/live_views.h"

#include <string>

namespace caliper_live { struct Snapshot; }

namespace caliper_live_views {

class AutoRange {
public:
    bool resolve(const CaliperLiveSnapshot& s, float* lo, float* hi, std::string* why);
    void resolve(const caliper_live::Snapshot& s, float* lo, float* hi);

    // The source resolves a slot before publication. Only a typed AUTO apply
    // establishes a fallback for later typed snapshots.
    void set_slot(float lo, float hi) {
        vmin_ = lo;
        vmax_ = hi;
    }

private:
    void remember(float a, float b, float* lo, float* hi);
    float vmin_ = 0.0f, vmax_ = 1.0f;
    bool have_range_ = false;
};

}  // namespace caliper_live_views
