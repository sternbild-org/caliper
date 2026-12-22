#include "views.h"
#include <iostream>
#include <vector>

// The Windows consumer supplies the views directly without a stream.
bool supply_views(caliper::embed::Core& core, caliper::Session&, const caliper::TensorView& hm_tv, int, int) {
    if (!core.show_heatmap("hm", hm_tv)) {
        std::cerr << "core.show_heatmap failed: " << core.last_error() << "\n";
        return false;
    }
    std::vector<float> loss_vec = {2.0f, 1.0f, 0.5f};
    if (!core.show_series("loss", caliper::TensorView::from_vector(loss_vec))) {
        std::cerr << "core.show_series failed: " << core.last_error() << "\n";
        return false;
    }
    return true;
}

void release_views(caliper::embed::Core&) {}
