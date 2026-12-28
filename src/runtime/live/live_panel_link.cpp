// Each panel owns its sorted indices. The frame thread updates the points
// selection when the link or sample changes. An unknown axis clears the link.
#include "runtime/live/live_panel_link.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace caliper_live_views {

bool PanelLink::set(const char* axis, std::vector<int64_t> items) {
    const std::string a = axis ? axis : "";
    const int old = link_axis;
    link_axis = a == "points" ? 1 : a == "rows" ? 2 : a == "columns" ? 3 : a == "steps" ? 4 : 0;
    std::sort(items.begin(), items.end());
    items.erase(std::unique(items.begin(), items.end()), items.end());
    link_items = link_axis ? std::move(items) : std::vector<int64_t>();
    ++link_version;
    return old == 1 && link_axis != 1;
}

// Whether a linked selection holds an item in the source range [a, b).
bool PanelLink::intersects(int64_t a, int64_t b) const {
    auto it = std::lower_bound(link_items.begin(), link_items.end(), a);
    return it != link_items.end() && *it < b;
}

bool PanelLink::refresh_points(uint64_t updates) {
    if (link_axis != 1 || (link_for_version == link_version && link_for_updates == updates)) return false;
    link_for_version = link_version;
    link_for_updates = updates;
    return true;
}

}  // namespace caliper_live_views
