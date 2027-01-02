// Panel samples for native draws and panel.data.
#include <core/session/panel_sampling.h>

#include <core/blueprint/blueprint.h>

#include <algorithm>
#include <cmath>

namespace caliper_builder {

GridSample sample_panel_grid(std::int64_t rows, std::int64_t cols, std::int64_t limit, bool image) {
    auto sr = panel_stride(rows, limit);
    auto sc = panel_stride(cols, limit);
    if (image) sr = sc = std::max(sr, sc);
    // Each axis starts at index zero and includes its last partial interval.
    return {sr, sc, 1 + (rows - 1) / sr, 1 + (cols - 1) / sc};
}

PanelHistogram panel_histogram(const std::vector<double>& values, double lo, double hi,
                               std::optional<std::int64_t> bins) {
    // The default preserves the bin boundaries of saved blueprints without a bin count.
    // The blueprint format permits one or more bins up to kMaxBins.
    const auto count = std::clamp<std::int64_t>(bins.value_or(64), 1, blueprint::limits::kMaxBins);
    PanelHistogram result;
    result.lo = lo;
    result.hi = hi;
    result.counts.resize(static_cast<std::size_t>(count));
    const double width = (hi - lo) / static_cast<double>(count);
    for (double value : values) {
        if (!std::isfinite(value)) continue;
        if (value < lo || value > hi) {
            ++result.outside;
            continue;
        }
        // Each bin includes its lower edge. The last bin also includes the upper end of the range.
        const auto bin = static_cast<std::int64_t>(std::floor((value - lo) / width));
        ++result.counts[static_cast<std::size_t>(std::min(count - 1, bin))];
        ++result.total;
    }
    return result;
}

}  // namespace caliper_builder
