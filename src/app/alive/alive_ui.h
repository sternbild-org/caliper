#pragma once

#include "app/alive/agent_presence.h"
#include "app/alive/connection_pill.h"
#include "app/alive/freshness.h"
#include "app/alive/heartbeat.h"
#include "app/alive/load_log.h"
#include "app/alive/reason_line.h"
#include "runtime/ui/window_bars.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <cstdint>
#include <string_view>

namespace caliper_alive {

// 1. Status-bar heartbeat: Sternbild live diamond (filled teal when running/stepping,
//    subtle 1 px outer halo only while pulse > 0, outlined teal when starting,
//    outlined secondary when still) followed by tabular summary text. Clickable so
//    the finished launch log remains reachable from the status bar.
ImRect draw_status_heartbeat(const HeartbeatSnapshot& snap,
                             bool* out_clicked = nullptr,
                             bool has_launch_log = false);
float status_heartbeat_width(const HeartbeatSnapshot& snap);

// 2. Per-view freshness: tabular mono "step N" when caught up or paused, and gold
//    "step N" + secondary " · updated K s ago" when behind the active run step.
ImRect draw_view_freshness_in_header(ImDrawList* dl,
                                     const ImRect& header_rect,
                                     const ViewFreshness& fresh,
                                     float right_pad = 10.0f);
ImRect draw_view_freshness_inline(const ViewFreshness& fresh);

// 3. An instrument tab with the marks of its activity (caliper_ui::draw_tab_marks), and the lost snapshots in a tooltip.
ImRect draw_instrument_tab_item(const char* id,
                                const char* label,
                                bool selected,
                                const caliper_ui::TabMarks& marks,
                                const std::string& loss,
                                bool* clicked = nullptr);

// 4. Agent presence: 1 px square-cornered status plate when kind != none, colored
//    by activity role without decorative animation.
ImRect draw_agent_presence(const AgentPresenceSnapshot& presence);
float agent_presence_width(const AgentPresenceSnapshot& presence);

// 5. Connection pill: 1 px square-cornered route plate showing device, backend,
//    and route state ("Mac · Metal · local", "GB10 · CUDA · live",
//    "GB10 · CUDA · reconnecting…", "Mac · Metal · starting").
ImRect draw_connection_pill(const ConnectionPillModel& pill);
float connection_pill_width(const ConnectionPillModel& pill);

// 6. Launch log: single-line launch summary bar with name-only "Details" button.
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

// 7. View loading cover: covers view_rect with a 1 px framed teal loading bar
//    (determinate from real counts when gate.progress_01 is set, indeterminate
//    sliding shuttle when unset) and one single reason line underneath while
//    gate.covered is true; draws nothing once ready so the view appears all at once.
ImRect draw_view_loading_cover(const ImRect& view_rect,
                               const ViewGateStatus& gate,
                               std::string_view view_title = "",
                               double anim_phase_01 = -1.0);

}  // namespace caliper_alive
