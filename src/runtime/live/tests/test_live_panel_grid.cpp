// A replacement panel must receive a cell even when the panel count stays the same.
#include "runtime/live/live_panel_grid.h"

#include "runtime/embed/embed_core.h"
#include "runtime/live/live_panel_store.h"

#include <doctest/doctest.h>

#include <memory>

namespace caliper_live_views {

TEST_CASE("a replacement panel joins the grid at the same canvas size") {
    CaliperLiveViewsState state;
    CaliperCore core;
    core.live_views = &state;
    // The smaller reference canvas from UI Principles.
    core.canvas_w = 1440;
    core.canvas_h = 900;
    state.views.push_back(std::make_unique<View>("loss", CALIPER_LIVE_KIND_SERIES));
    layout_views(&core);
    const auto original = state.grid_gen;
    REQUIRE(original != 0);
    state.views.front() = std::make_unique<View>("loss", CALIPER_LIVE_KIND_SERIES);
    layout_views(&core);
    CHECK(state.grid_gen != original);
    CHECK(state.views.front()->cell_gen == state.grid_gen);
}

}  // namespace caliper_live_views
