#include "views.h"
#include <iostream>

bool supply_views(caliper::embed::Core& core, caliper::Session& sess, const caliper::TensorView&,
                  int width, int height) {
    if (!core.attach(sess)) {
        std::cerr << "core.attach failed: " << core.last_error() << "\n";
        return false;
    }
    // The consumer publishes one heatmap and three loss samples. Pump the
    // attached stream until the reader reports both complete views.
    for (;;) {
        core.frame();
        const auto heatmap = core.live_view_info("hm");
        if (heatmap && heatmap->width == width && heatmap->height == height &&
            core.live_view_values("loss").size() >= 3u && core.live_view_count() >= 2)
            return true;
    }
}

void release_views(caliper::embed::Core& core) { core.detach(); }
