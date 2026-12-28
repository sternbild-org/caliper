// PointSelection keeps the selected points of one panel on the frame thread.
// The panel keeps the draw buffers. A miss gives an empty selection.
#pragma once

#include "compute/live/live_source.h"

#include <cstdint>
#include <string>
#include <vector>

namespace caliper_live_views {

// The frame thread owns one selection per sample. Each replacement changes
// the version. A clear changes it only if the selection held points.
class PointSelection {
public:
    const std::vector<uint8_t>& flags() const { return flags_; }
    uint64_t count() const { return count_; }
    uint64_t version() const { return version_; }

    void clear();
    // Both vectors contain screen coordinate pairs. Return the event detail in source rows.
    std::string select_polygon(const std::vector<float>& pr, const std::vector<float>& poly,
                               const caliper_live::PayloadAxis* axis);
    // The host supplies the linked items in source order.
    void select_linked(uint64_t n, const std::vector<int64_t>& items, const caliper_live::PayloadAxis* axis);

private:
    void replace(std::vector<uint8_t> flags, uint64_t count);

    std::vector<uint8_t> flags_;   // one flag per point, empty for no selection
    uint64_t count_ = 0;
    uint64_t version_ = 0;
};

}  // namespace caliper_live_views
