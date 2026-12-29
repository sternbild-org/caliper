// The panel grid assigns cells to windows in creation order on the frame thread.
// The store owns the grid and each panel owns its cell. Audio has no window.
// The host places a window without a cell. ImGui keeps manual placements.
#pragma once

#include <cstdint>

namespace caliper_live_views {

// A new generation applies to all windows, even after a replacement at the same size.
struct PanelGrid {
    bool update(float x, float y, float w, float h, int windows, bool placed);
    std::uint64_t grid_gen = 0;

private:
    float grid_sig[5] = {};  // Work area x, y, width, height and window count.
};

// Only the frame thread applies and observes a cell around ImGui::Begin.
struct PanelCell {
    bool apply_placement();
    void observe_placement();
    // For a panel that replaces `old` under the same name. The grid gives it a new cell, and a window that the person
    // placed stays in its place.
    void keep_window(const PanelCell& old) { off_grid = old.off_grid; }

    float cell[4] = {};  // Screen position and size.
    std::uint64_t cell_gen = 0;

private:
    std::uint64_t applied_gen = 0;
    float applied[4] = {};
    bool applied_now = false;
    bool off_grid = false;
};

}  // namespace caliper_live_views
