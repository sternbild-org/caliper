// The panel draws all selected points even when the event omits some indices.
#include "runtime/live/live_point_selection.h"

#include "runtime/live/live_panel_events.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>

namespace caliper_live_views {
namespace {

constexpr size_t kMaxEventIndices = 32768;       // wire protocol v3, Events

}  // namespace

void PointSelection::clear() {
    if (!flags_.empty()) ++version_;
    flags_.clear();
    count_ = 0;
}

// The browser element's selection of points (sdk/js/views/points.ts): the
// points whose screen position is inside the polygon (even-odd rule), reported
// as indices into the sample and their source rows, at most 32,768 of each.
std::string PointSelection::select_polygon(const std::vector<float>& pr, const std::vector<float>& poly,
                                           const caliper_live::PayloadAxis* axis) {
    const size_t m = poly.size() / 2;
    float xmin = INFINITY, xmax = -INFINITY, ymin = INFINITY, ymax = -INFINITY;
    for (size_t k = 0; k < m; ++k) {
        xmin = std::min(xmin, poly[2 * k]); xmax = std::max(xmax, poly[2 * k]);
        ymin = std::min(ymin, poly[2 * k + 1]); ymax = std::max(ymax, poly[2 * k + 1]);
    }
    const uint64_t n = pr.size() / 2;
    std::vector<uint8_t> sel(n, 0);
    std::vector<int64_t> idx;
    for (uint64_t i = 0; i < n; ++i) {
        const float px = pr[2 * i], py = pr[2 * i + 1];
        if (!(px >= xmin && px <= xmax && py >= ymin && py <= ymax)) continue;
        bool inside = false;
        for (size_t a = 0, b = m - 1; a < m; b = a++) {
            const float ax = poly[2 * a], ay = poly[2 * a + 1], bx = poly[2 * b], by = poly[2 * b + 1];
            if ((ay > py) != (by > py) && px < ((bx - ax) * (py - ay)) / (by - ay) + ax) inside = !inside;
        }
        if (inside) {
            sel[i] = 1;
            idx.push_back((int64_t)i);
        }
    }
    replace(std::move(sel), idx.size());
    const bool cut = idx.size() > kMaxEventIndices;
    if (cut) idx.resize(kMaxEventIndices);
    std::vector<int64_t> rows(idx.size());
    for (size_t k = 0; k < idx.size(); ++k) rows[k] = source_index(axis, idx[k]);
    Detail d;
    d.ints("indices", idx).ints("row_ids", rows);
    if (cut) d.flag("truncated", true);
    return d.str();
}

void PointSelection::select_linked(uint64_t n, const std::vector<int64_t>& items,
                                   const caliper_live::PayloadAxis* axis) {
    std::vector<uint8_t> sel(n, 0);
    uint64_t count = 0;
    for (uint64_t i = 0; i < n; ++i)
        if (std::binary_search(items.begin(), items.end(), source_index(axis, (int64_t)i))) {
            sel[i] = 1;
            ++count;
        }
    replace(std::move(sel), count);
}

void PointSelection::replace(std::vector<uint8_t> flags, uint64_t count) {
    flags_ = count ? std::move(flags) : std::vector<uint8_t>();
    count_ = count;
    ++version_;
}

}  // namespace caliper_live_views
