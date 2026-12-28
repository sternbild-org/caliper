// Keep the child order and link regions of nested areas on the piece thread.
// The backend owns the panel bounds. An unmatched end returns no parent bounds.
#pragma once

#include "protocol/base/thread_role.h"
#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_frame.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_imgui_flow.h"
#include "runtime/interface_engine/ui_text_regions.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <cstddef>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace caliper_ui {

class UiPieceBody;

class ImGuiArea {
public:
    std::pair<ImRect, bool> begin(std::string_view id, float x, float y, float w, float h,
                                  const UiAreaOptions& opts, ImRect panel, ImGuiFlow& flow,
                                  UiPieceBody& body, UiTextRegions& regions);
    void link_write();
    void link_read(UiLinkReadKind kind, std::string_view id);
    std::optional<ImRect> end(const UiLookColors& look, ImGuiFlow& flow, UiPieceBody& body, UiTextRegions& regions);
    std::vector<UiAreaLinkRegion> finish();

private:
    struct AreaChildEntry {
        ImGuiWindow* window = nullptr;
        double order = 0.0;
        std::size_t seq = 0;
    };

    struct AreaScope {
        ImGuiWindow* parent_window = nullptr;
        ImGuiWindow* child_window = nullptr;
        ImVec2 saved_cursor_pos{};
        ImVec2 saved_cursor_pos_prev_line{};
        ImVec2 saved_cursor_max_pos{};
        ImVec2 saved_ideal_max_pos{};
        ImVec2 saved_prev_line_size{};
        ImVec2 saved_curr_line_size{};
        bool saved_is_same_line = false;
        bool saved_is_set_pos = false;
        ImVec2 saved_panel_min{};
        ImVec2 saved_panel_max{};
        ImGuiFlow::State saved_flow;
        ImVec2 area_min{};
        ImVec2 area_max{};
        double order = 0.0;
        std::size_t seq = 0;
        bool border = false;
        bool scroll = false;
        bool visible = false;
    };

    static void apply_child_order(std::vector<AreaChildEntry>& entries);

    caliper_host::ThreadRole thread_;
    std::vector<UiAreaLinkRegion> area_links_ CALIPER_GUARDED_BY(thread_);
    std::vector<AreaScope> area_stack_ CALIPER_GUARDED_BY(thread_);
    std::vector<std::pair<ImGuiWindow*, std::vector<AreaChildEntry>>> area_children_by_parent_ CALIPER_GUARDED_BY(thread_);
    std::size_t next_area_seq_ CALIPER_GUARDED_BY(thread_) = 0;
};

}  // namespace caliper_ui
