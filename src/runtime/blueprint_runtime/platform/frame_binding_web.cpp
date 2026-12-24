#include "runtime/blueprint_runtime/platform/frame_binding.h"

namespace caliper_host {
namespace blueprint = caliper_builder::blueprint;
caliper_draw::DrawHost::Evaluate draw_param_values(const caliper_builder::ValueStore* values,
                                                 const caliper_builder::StepHistorySource* history) {
    if (!values) return {};
    return [values, history](const blueprint::Reference& ref) -> nlohmann::json {
        if (history && ref.kind == blueprint::Reference::Kind::state && ref.target == blueprint::kCursorState) {
            // Cursor bindings select the same frame as caliper_view and the resources.
            if (!ref.field || *ref.field == "step") return history->frame_cursor().step;
            if (*ref.field == "live") return history->frame_cursor().live;
        }
        return values->value(ref);
    };
}

std::optional<std::int64_t> held_draw_step(caliper_ui::UiFrameInput& input) {
    if (input.cursor.live) return std::nullopt;
    // An evaluation can arrive after the cursor stops. Keep the held frame visible.
    input.step = input.cursor.step;
    return input.cursor.step;
}
}
