// Update the progress of one panel without a draw context.
#include "runtime/interface_engine/ui_panel_loading.h"

#include <algorithm>

namespace caliper_ui {

UiPanelLoading::UiPanelLoading(int last_frame, int stage_id, float since, float fill)
    : last_frame_(last_frame), stage_id_(stage_id), since_(since), fill_(fill) {}

bool UiPanelLoading::advance(int frame, caliper::LoadStageId stage, double now, std::optional<double> fraction) {
    const bool fresh = last_frame_ < frame - 1;
    const bool restart = fresh || stage_id_ != static_cast<int>(stage);
    if (restart)
        since_ = static_cast<float>(now);
    last_frame_ = frame;
    stage_id_ = static_cast<int>(stage);
    const float clamped_fraction = fraction ? std::clamp(static_cast<float>(*fraction), 0.0f, 1.0f) : 0.0f;
    fill_ = fraction ? std::max(fresh ? 0.0f : fill_, clamped_fraction) : 0.0f;
    return restart;
}

}  // namespace caliper_ui
