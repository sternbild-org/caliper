// Draw the 3-D point plots of one piece in their own ImPlot3D context.
// The backend handles layout and records the result. A clipped plot returns no view.
// Destroy the plot context before its ImGui context.
#pragma once

#include "protocol/base/thread_role.h"
#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_imgui.h"

#include <imgui.h>
#include <implot3d.h>

#include <array>
#include <map>
#include <memory>
#include <optional>
#include <string_view>

namespace caliper_ui {

// The piece owns the context. A live piece hands it to the frame thread between draws.
// Only the thread that draws the piece can change the presses.
class UiPlot3DStore {
public:
    void create();
    void destroy();
    void select() const;
    void prepare(ImPlot3DContext* parent);
    std::optional<UiPlot3DView> draw(std::string_view label, const UiPlotSourcePoints& pts,
                                     const UiPlot3DOptions& opts, const UiLookColors& look, ImVec2 size);

private:
    struct Press {
        bool down = false, restorable = false;
        float max_d2 = 0;
        std::array<double, 4> start = {}, last = {};
    };

    std::unique_ptr<ImPlot3DContext, decltype(&ImPlot3D::DestroyContext)> context_{nullptr, ImPlot3D::DestroyContext};
    caliper_host::ThreadRole draw_thread_;
    std::map<ImGuiID, Press> presses_ CALIPER_GUARDED_BY(draw_thread_);
};

}  // namespace caliper_ui
