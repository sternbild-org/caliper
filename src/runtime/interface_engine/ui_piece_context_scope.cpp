// Select the host contexts as a group and restore the saved group.
#include "runtime/interface_engine/ui_piece_context_scope.h"

#include "runtime/interface_engine/ui_panel_host.h"

#include <imgui.h>
#include <implot.h>
#include <implot3d.h>

namespace caliper_ui {

void UiPieceContextScope::select(const UiPanelHost& host) const {
    host.select_piece_context();
}

void UiPieceContextScope::restore() const {
    ImGui::SetCurrentContext(imgui);
    ImPlot::SetCurrentContext(implot);
    ImPlot3D::SetCurrentContext(implot3d);
}

}  // namespace caliper_ui
