// Track panel progress and stage time across consecutive frames.
// The frame thread owns the values. The panel saves them in its window.
// A gap starts a new interval. Unknown progress clears the fill.
#pragma once

#include "core/load_stage.h"

#include <optional>

namespace caliper_ui {

class UiPanelLoading {
public:
    UiPanelLoading(int last_frame, int stage_id, float since, float fill);

    // Return true when the panel must save a new start time for this stage.
    bool advance(int frame, caliper::LoadStageId stage, double now, std::optional<double> fraction);
    int last_frame() const { return last_frame_; }
    int stage_id() const { return stage_id_; }
    float since() const { return since_; }
    float fill() const { return fill_; }

private:
    int last_frame_;
    int stage_id_;
    float since_;
    float fill_;
};

}  // namespace caliper_ui
