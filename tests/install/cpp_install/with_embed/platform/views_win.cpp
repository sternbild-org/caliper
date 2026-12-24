#include "views.h"
#include <iostream>
#include <vector>

// The Windows consumer supplies the views directly without a stream.
bool supply_views(caliper::embed::Core& core, caliper::Session&, const caliper::TensorView& hm_tv, int, int,
                  std::vector<float>& loss) {
    if (!core.show_heatmap("hm", hm_tv)) {
        std::cerr << "core.show_heatmap failed: " << core.last_error() << "\n";
        return false;
    }
    if (!core.show_series("loss", caliper::TensorView::from_vector(loss))) {
        std::cerr << "core.show_series failed: " << core.last_error() << "\n";
        return false;
    }
    return true;
}

void release_views(caliper::embed::Core&) {}
