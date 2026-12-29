// Report clipped and overlapping text for one draw of a piece.
// The backend supplies clip regions. Empty or invalid rectangles add no item.
#pragma once

#include <imgui.h>

#include <string>
#include <string_view>
#include <vector>

namespace caliper_ui {

// The piece thread collects the rectangles for one draw. The region tracker
// supplies each region number and the rule for vertical clipping.
class UiTextLayout {
public:
    void record(
        std::string_view text,
        float x0,
        float y0,
        float x1,
        float y1,
        ImVec2 clip_min,
        ImVec2 clip_max,
        int region_id,
        bool check_vertical_clip,
        bool allow_outside_viewport);
    void analyze(
        std::vector<std::string>& clipped_out,
        std::vector<std::string>& overlap_out) const;

private:
    struct UiTextItem {
        std::string text;
        float x0 = 0.0f;
        float y0 = 0.0f;
        float x1 = 0.0f;
        float y1 = 0.0f;
        float clip_x0 = 0.0f;
        float clip_y0 = 0.0f;
        float clip_x1 = 0.0f;
        float clip_y1 = 0.0f;
        int region_id = 0;
        bool check_vertical_clip = true;
        bool allow_outside_viewport = false;
    };
    std::vector<UiTextItem> text_items_;
};

}  // namespace caliper_ui
