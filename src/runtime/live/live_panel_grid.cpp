// Apply each new grid once. A manual move, resize or dock takes a window off the grid.
#include "runtime/live/live_panel_grid.h"

#include "runtime/embed/embed_core.h"
#include "runtime/live/live_panel_store.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace caliper_live_views {
namespace {
constexpr float kMinCellW = 340.0f, kMinCellH = 240.0f;   // the size a view wants at least
constexpr float kGap = 8.0f;

// The columns that give the worst cell the most room against kMinCell (the
// rows follow): no cell is squeezed to a strip while another has room.
int grid_columns(int n, float w, float h) {
    int best = 1;
    float score = -1.0f;
    for (int cols = 1; cols <= n; ++cols) {
        const int rows = (n + cols - 1) / cols;
        const float cw = (w - kGap * (float)(cols + 1)) / (float)cols;
        const float ch = (h - kGap * (float)(rows + 1)) / (float)rows;
        const float sc = std::min(cw / kMinCellW, ch / kMinCellH);
        if (sc > score + 1e-4f) {
            score = sc;
            best = cols;
        }
    }
    return best;
}
}  // namespace

bool PanelGrid::update(float x, float y, float w, float h, int windows, bool placed) {
    const float sig[5] = {x, y, w, h, (float)windows};
    if (grid_gen && placed && std::equal(sig, sig + 5, grid_sig)) return false;
    std::copy(sig, sig + 5, grid_sig);
    ++grid_gen;
    return true;
}

bool PanelCell::apply_placement() {
    if (!cell_gen) return false;
    applied_now = false;
    if (off_grid) return true;   // the person's place, kept by ImGui
    if (applied_gen != cell_gen) {
        ImGui::SetNextWindowPos(ImVec2(cell[0], cell[1]), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(cell[2], cell[3]), ImGuiCond_Always);
        std::copy(cell, cell + 4, applied);
        applied_gen = cell_gen;
        applied_now = true;
    }
    return true;
}

void PanelCell::observe_placement() {
    if (!cell_gen || off_grid || applied_now || !applied_gen) return;
    const ImVec2 p = ImGui::GetWindowPos(), sz = ImGui::GetWindowSize();
    const bool moved = std::fabs(p.x - applied[0]) > 0.5f || std::fabs(p.y - applied[1]) > 0.5f ||
                       std::fabs(sz.x - applied[2]) > 0.5f || std::fabs(sz.y - applied[3]) > 0.5f;
    if (moved || ImGui::IsWindowDocked()) off_grid = true;
}

void layout_views(CaliperCore* core) {
    if (!core || !core->live_views || core->views_bare) return;
    const auto& views = core->live_views->views;
    PanelGrid& grid = *core->live_views;
    // Audio supplies samples to the catalog but has no window in draw_view.
    const auto has_window = [](const View& v) { return v.kind != kKindAudio; };
    int n = 0;
    bool placed = true;
    for (const auto& view : views) {
        if (!has_window(*view)) continue;
        ++n;
        // A replacement can keep the window count but still need a cell.
        if (view->cell_gen != grid.grid_gen) placed = false;
    }
    if (n == 0) return;
    const float x = core->hosted ? core->area_x : 0.0f, y = core->hosted ? core->area_y : 0.0f;
    const float w = (float)core->canvas_w / core->scale, h = (float)core->canvas_h / core->scale;
    if (!grid.update(x, y, w, h, n, placed)) return;
    const int cols = grid_columns(n, w, h);
    const int rows = (n + cols - 1) / cols;
    const float cw = std::max(120.0f, (w - kGap * (float)(cols + 1)) / (float)cols);
    const float ch = std::max(90.0f, (h - kGap * (float)(rows + 1)) / (float)rows);
    int i = 0;
    for (const auto& view : views) {
        if (!has_window(*view)) continue;
        PanelCell& v = *view;
        const int r = i / cols, c = i % cols;
        v.cell[0] = std::floor(x + kGap + (float)c * (cw + kGap));
        v.cell[1] = std::floor(y + kGap + (float)r * (ch + kGap));
        v.cell[2] = std::floor(cw);
        v.cell[3] = std::floor(ch);
        v.cell_gen = grid.grid_gen;
        ++i;
    }
}

bool window_before(CaliperCore* core, const std::string& name) {
    if (!core || core->views_bare) return false;
    PanelCell* cell = find(core, name.c_str());
    return cell && cell->apply_placement();
}

void window_after(CaliperCore* core, const std::string& name) {
    if (!core || core->views_bare) return;
    if (PanelCell* cell = find(core, name.c_str())) cell->observe_placement();
}

int window_flags() {
    // A new panel must not take focus from the page.
    return ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoFocusOnAppearing;
}

}  // namespace caliper_live_views
