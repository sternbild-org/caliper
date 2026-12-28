// Resolve the mapping range of a live snapshot. Each AutoRange owns its fallback state.
// Both overloads borrow the snapshot for the call. The typed overload reports invalid
// endpoints or missing statistics through why. Live views call this code on the frame thread.
#include "runtime/live/live_auto_range.h"

#include "caliper/live.h"
#include "caliper/live_views.h"
#include "compute/live/live_source.h"

#include <cmath>

namespace caliper_live_views {

void AutoRange::remember(float a, float b, float* lo, float* hi) {
    if (!std::isfinite(a) || !std::isfinite(b)) {
        a = have_range_ ? vmin_ : 0.0f;
        b = have_range_ ? vmax_ : 1.0f;
    } else {
        if (a == b) { a -= 0.5f; b += 0.5f; }
        vmin_ = a;
        vmax_ = b;
        have_range_ = true;
    }
    *lo = a;
    *hi = b;
}

// AUTO ends from stats[0..1] (the producer's GPU aminmax), fixed ends from the
// snapshot. A non-finite AUTO range (an all-NaN tensor) keeps the previous
// finite one; a flat AUTO range widens by +-0.5 (like _convert.py).
bool AutoRange::resolve(const CaliperLiveSnapshot& s, float* lo, float* hi,
                        std::string* why) {
    const bool amin = (s.flags & CALIPER_LIVE_APPLY_AUTO_VMIN) != 0;
    const bool amax = (s.flags & CALIPER_LIVE_APPLY_AUTO_VMAX) != 0;
    float a = s.vmin, b = s.vmax;
    if (amin) {
        if (!s.stats || s.stats_count < 1) {
            *why = "AUTO_VMIN needs stats[0] (stats is NULL or stats_count < 1)";
            return false;
        }
        a = s.stats[0];
    }
    if (amax) {
        if (!s.stats || s.stats_count < 2) {
            *why = "AUTO_VMAX needs stats[1] (stats is NULL or stats_count < 2)";
            return false;
        }
        b = s.stats[1];
    }
    if (!amin && !std::isfinite(a)) { *why = "vmin must be finite"; return false; }
    if (!amax && !std::isfinite(b)) { *why = "vmax must be finite"; return false; }
    if (amin || amax) {
        remember(a, b, lo, hi);
    } else {
        *lo = a;
        *hi = b;
    }
    return true;
}

// Resolve the mapping range of a heatmap snapshot: AUTO ends from the GPU
// aminmax, fixed ends from the publish metadata; non-finite stats keep the
// previous finite range; a flat range widens by +-0.5 (like _convert.py).
void AutoRange::resolve(const caliper_live::Snapshot& s, float* lo, float* hi) {
    const float st0 = s.stats && s.stats_count > 0 ? s.stats[0] : 0.0f;
    const float st1 = s.stats && s.stats_count > 1 ? s.stats[1] : 0.0f;
    float a = (s.flags & CALIPER_LIVE_SNAP_AUTO_VMIN) ? st0 : s.vmin;
    float b = (s.flags & CALIPER_LIVE_SNAP_AUTO_VMAX) ? st1 : s.vmax;
    remember(a, b, lo, hi);
}

}  // namespace caliper_live_views
