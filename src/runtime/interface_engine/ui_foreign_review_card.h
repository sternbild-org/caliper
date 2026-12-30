// Draw the foreign review card on the frame thread and return the decision and widget record.
// The caller owns the review data and decides whether to submit the decision.
#pragma once

#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_imgui_look.h"
#include "runtime/interface_engine/ui_limits.h"

#include <imgui.h>

#include <string>
#include <vector>

namespace caliper_ui {

struct UiForeignReviewInfo {
    std::string program_id;
    std::string piece_pin;
    std::string piece_from;
    std::string piece_hash;
    std::string origin;
    double frame_ms = limits::kFrameMsDefault;
    std::string limits_summary;
    std::string source_preview;
    bool allow_approve = false;
};

struct UiForeignReviewResult {
    bool approved = false;
    std::vector<UiWidgetRect> widgets;
};

UiForeignReviewResult draw_ui_foreign_review_card(
    ImVec2 rect_min,
    ImVec2 rect_max,
    const UiForeignReviewInfo& info,
    const UiLookColors& look,
    const std::string& panel_id = {});

}  // namespace caliper_ui
