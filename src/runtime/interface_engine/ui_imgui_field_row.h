// Lay out labeled fields and keep the last track input on the piece thread.
// The backend records the items. An unmatched end leaves the stack unchanged.
#pragma once

#include "protocol/base/thread_role.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_imgui_flow.h"

#include <imgui.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace caliper_ui {

class ImGuiUiBackend;

class ImGuiFieldRow {
public:
    struct Metrics {
        float total_w = 0.0f;
        float label_w = 0.0f;
        float label_gap = 0.0f;
        float control_w = 0.0f;
        float value_gap = 0.0f;
        float value_w = 0.0f;
        bool has_value = false;
    };

    enum class Column { Label, Value };

    void begin(ImGuiUiBackend& ui, const UiLookColors& look, ImGuiFlow& flow,
               std::string_view label, std::optional<std::string_view> value_text);
    void end(ImGuiUiBackend& ui, const UiLookColors& look, ImGuiFlow& flow);
    float control_width(float fallback) const;
    float consume_width() const;
    // `value_w` is the width of the longest value text, and none without a value column. A cut number reads as
    // another number, thus a `number` shows complete or does not show. With fixed decimals, one of the two ends of a
    // slider has the longest text. The width must not follow the present value, because a drag reads the value from
    // the position in the track. A format with %g can give a longer text between the ends, and the row then cuts it.
    static Metrics metrics(float total_w, std::optional<float> value_w, bool number, const UiLookColors& look);
    static void draw_column(ImGuiUiBackend& ui, const UiLookColors& look, Column column,
                            ImVec2 origin, float width, float row_h, std::string_view text);
    void capture_item(bool released_after_edit = false);
    void clear_item();
    bool hovered(bool allow_disabled) const;
    bool deactivated_after_edit() const;

private:
    struct LastFieldItemState {
        bool valid = false;
        bool hovered = false;
        bool hovered_allow_disabled = false;
        bool deactivated_after_edit = false;
    };

    struct FieldRowState {
        std::string label;
        std::string value_text;
        ImVec2 origin{0.0f, 0.0f};
        float row_h = 0.0f;
        Metrics metrics{};
    };

    caliper_host::ThreadRole thread_;
    std::vector<FieldRowState> field_row_stack_ CALIPER_GUARDED_BY(thread_);
    LastFieldItemState last_field_item_ CALIPER_GUARDED_BY(thread_){};
};

}  // namespace caliper_ui
