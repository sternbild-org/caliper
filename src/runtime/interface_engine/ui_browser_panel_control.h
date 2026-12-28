// Draw the Stop or Restart button for a browser panel and test its last rectangle.
// The host controls the script. A hidden button accepts no press.
#pragma once

#include "runtime/interface_engine/ui_imgui_look.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace caliper_ui {

struct UiWidgetRect;

// The frame thread owns the rectangle of the last browser control.
class UiBrowserPanelControl {
public:
    bool pressed() const;
    bool visible() const;
    void invalidate();
    UiWidgetRect draw(ImVec2 min, ImVec2 max, const UiLookColors& look, bool stopped, double elapsed_ms);

private:
    ImRect button;
    int control_frame = -1;
};

}  // namespace caliper_ui
