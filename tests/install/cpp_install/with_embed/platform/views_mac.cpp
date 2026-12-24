#include "views.h"
#include <iostream>

bool supply_views(caliper::embed::Core& core, caliper::Session& sess, const caliper::TensorView&,
                  int width, int height, std::vector<float>& loss) {
    if (!core.attach(sess)) {
        std::cerr << "core.attach failed: " << core.last_error() << "\n";
        return false;
    }
    // The sender publishes one heatmap and all samples before the core attaches.
    std::vector<float> received;
    do {
        core.frame();
        received = core.live_view_values("loss");
    } while (core.live_view_count() < 2 || received.size() < loss.size());
    const auto info = core.live_view_info("hm");
    if (!info || info->width != width || info->height != height || received != loss) {
        std::cerr << "received different heatmap dimensions or series values\n";
        core.detach();
        return false;
    }
    return true;
}

void release_views(caliper::embed::Core& core) { core.detach(); }
