// Binds native draw parameters to the value store.
#include "runtime/blueprint_runtime/platform/frame_binding.h"

namespace caliper_host {
namespace blueprint = caliper_builder::blueprint;
caliper_draw::DrawHost::Evaluate draw_param_values(const caliper_builder::ValueStore* values,
                                                 const caliper_builder::StepHistorySource* history) {
    if (!values) return {};
    (void)history;
    return [values](const blueprint::Reference& ref) { return values->value(ref); };
}

std::optional<std::int64_t> held_draw_step(caliper_ui::UiFrameInput&) {
    // Native panel inputs already contain the step of the selected source.
    return std::nullopt;
}
}
