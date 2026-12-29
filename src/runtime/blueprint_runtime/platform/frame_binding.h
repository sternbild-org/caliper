// Resolves draw parameters and held cursor steps for blueprint frames.
#pragma once

#include "runtime/draw/draw_host.h"
#include "runtime/interface_engine/ui_vm.h"
#include <core/session/history.h>
#include <core/session/values.h>

namespace caliper_host {
caliper_draw::DrawHost::Evaluate draw_param_values(const caliper_builder::ValueStore* values,
                                                 const caliper_builder::StepHistorySource* history);
// A held cursor can supply the step in the absence of a new source.
std::optional<std::int64_t> held_draw_step(caliper_ui::UiFrameInput& input);
}
