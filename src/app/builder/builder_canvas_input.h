// BuilderCanvasInput tracks presses, drags, drop targets and dividers on the frame thread.
// The pane supplies the commands and draws the overlays from the current input.
#pragma once

#include "app/builder/builder_drop.h"
#include "app/builder/builder_pane_layout.h"

#include <functional>
#include <string>
#include <vector>

namespace caliper_host {

class BuilderCanvasInput {
public:
    struct Actions {
        std::function<void(const std::string&)> focus_panel;
        std::function<void(const std::string&)> begin_gesture;
        std::function<void()> end_gesture;
        std::function<void(const std::string&, double)> set_ratio;
        std::function<int(const std::string&)> slot_count;
        std::function<void(const DragPayload&, const DropHit&)> drop;
    };
    struct Hover {
        const BlueprintLayoutSplit* grip;
        std::string header;
    };

    void claim(const BlueprintRect& rect) { claims_.push_back(rect); }
    void clear_claims() { claims_.clear(); }
    void press(DragPayload payload, float x, float y);
    void move_press(bool down, float x, float y, float scale);
    bool tap(float x, float y, float scale) const;
    void clear_drag();
    bool cancel();
    void enter_graph();
    Hover update(const BlueprintLayout& layout, const BlueprintRect& canvas, const BuilderPaneMetrics& metrics,
                 float x, float y, float strip, float scale, bool locked, const Actions& actions);

    const DragPayload& dragging() const { return drag_; }
    const DropHit& hit() const { return hit_; }
    bool dividing() const { return dividing_; }
    const std::string& divider() const { return divider_; }
    double ratio() const { return ratio_; }

private:
    std::vector<BlueprintRect> claims_;
    DragPayload pressed_, drag_;
    DropHit hit_;
    float press_x_ = 0, press_y_ = 0;
    bool dividing_ = false;
    std::string divider_;
    double ratio_ = -1.0;
};

}  // namespace caliper_host
