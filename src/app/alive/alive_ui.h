#pragma once

#include "app/alive/agent_presence.h"
#include "app/alive/connection_pill.h"
#include "app/alive/freshness.h"
#include "app/alive/load_log.h"
#include "app/alive/reason_line.h"
#include "runtime/ui/run_heartbeat.h"
#include "runtime/ui/window_bars.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <cstdint>
#include <string_view>

namespace caliper_alive {

// 1. Per-view freshness: tabular mono "step N" when caught up or paused, and gold
//    "step N" + secondary " · updated K s ago" when behind the active run step.
ImRect draw_view_freshness_in_header(ImDrawList* dl,
                                     const ImRect& header_rect,
                                     const ViewFreshness& fresh,
                                     float right_pad = 10.0f);
ImRect draw_view_freshness_inline(const ViewFreshness& fresh);

// 2. An instrument tab with the marks of its activity (caliper_ui::draw_tab_marks), and the lost snapshots in a tooltip.
ImRect draw_instrument_tab_item(const char* id,
                                const char* label,
                                bool selected,
                                const caliper_ui::TabMarks& marks,
                                const std::string& loss,
                                bool* clicked = nullptr);

// 3. The agent as an item of the status bar, empty without an agent.
caliper_builder::PageStatus agent_status(const AgentPresenceSnapshot& presence);

// 4. The link with the script as an item of the status bar: the device, the backend and
//    the route ("Mac · Metal · local", "GB10 · CUDA · live", "GB10 · CUDA · reconnecting…",
//    "Mac · Metal · starting").
caliper_builder::PageStatus connection_status(const ConnectionPillModel& pill);

// 5. Launch log: single-line launch summary bar with name-only "Details" button.
//    Reserves only the 1-line bar height; when Details is open, renders the 5-stage
//    table as a floating top-z-order drop-down over the views without moving them.
ImRect draw_launch_log(LaunchLog& log,
                       std::int64_t now_ns,
                       float width = 0.0f,
                       ImRect* out_details_button = nullptr,
                       ImRect* out_close_button = nullptr);

// Floating launch log bar and/or status-bar-reopened Details drop-down rendered
// directly over work_area without moving or resizing workspace views.
ImRect draw_launch_log_overlay(const ImRect& work_area,
                               LaunchLog& log,
                               std::int64_t now_ns,
                               float scale = 0.0f,
                               ImRect* out_details_btn = nullptr,
                               ImRect* out_close_btn = nullptr);

// 6. View loading cover: covers view_rect with a 1 px framed teal loading bar
//    (determinate from real counts when gate.progress_01 is set, indeterminate
//    sliding shuttle when unset) and one single reason line underneath while
//    gate.covered is true; draws nothing once ready so the view appears all at once.
ImRect draw_view_loading_cover(const ImRect& view_rect,
                               const ViewGateStatus& gate,
                               std::string_view view_title = "",
                               double anim_phase_01 = -1.0);

}  // namespace caliper_alive
