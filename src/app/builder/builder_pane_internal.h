// The pane and its view share the look and metrics of one frame.
// Only the view updates these values on the frame thread.
#pragma once

#include "app/builder/builder_pane_draw.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"

namespace caliper_host {

class BuilderPaneView::Frame {
public:
    void begin(const BlueprintLook& look);
    const BlueprintLook& look() const { return look_; }
    const BuilderPaneMetrics& metrics() const { return metrics_; }
    float mono_h() const;

private:
    BlueprintLook look_;
    BuilderPaneMetrics metrics_;
};

}  // namespace caliper_host
