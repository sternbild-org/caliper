// Panel sampling selects the tensor entries and bin counts for a panel.
// Callers on any thread supply the data and own the result. They choose the limits and the display range.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace caliper_builder {

// The smallest stride that fits the sample budget. A nonpositive budget leaves the input intact.
// Divide before addition because the source size can reach the limit of the integer type.
template<class Size>
constexpr Size panel_stride(Size count, Size limit) {
    return limit <= 0 || count <= limit ? 1 : 1 + (count - 1) / limit;
}

struct GridSample {
    std::int64_t stride_r, stride_c;
    std::int64_t rows, cols;
};

// Both dimensions are positive. Images need a uniform stride to preserve the aspect ratio.
GridSample sample_panel_grid(std::int64_t rows, std::int64_t cols, std::int64_t limit, bool image);

struct PanelHistogram {
    std::vector<double> counts;
    double lo = 0.0, hi = 1.0;
    double total = 0.0;        // Values in the range.
    std::size_t outside = 0;   // Finite values outside the range.
};

// The caller supplies the nonempty range after the panel applies its options.
PanelHistogram panel_histogram(const std::vector<double>& values, double lo, double hi,
                               std::optional<std::int64_t> bins);

}  // namespace caliper_builder
