// A panel owns its sorted source indices and the versions last applied to
// points. The frame thread clears the link for an absent or unknown axis.
#pragma once

#include <cstdint>
#include <vector>

namespace caliper_live_views {

class PanelLink {
public:
    // True when the new link replaces a link to points with another axis or no axis.
    bool set(const char* axis, std::vector<int64_t> items);
    // Axis codes are 0 for none, 1 for points, 2 for rows, 3 for columns and 4 for steps.
    int axis() const { return link_axis; }
    const std::vector<int64_t>& items() const { return link_items; }
    bool intersects(int64_t a, int64_t b) const;
    bool refresh_points(uint64_t updates);

private:
    int link_axis = 0;
    std::vector<int64_t> link_items;
    uint64_t link_version = 0, link_for_version = 0, link_for_updates = 0;
};

}  // namespace caliper_live_views
