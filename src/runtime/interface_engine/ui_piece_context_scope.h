// Restore the caller's ImGui, ImPlot and ImPlot3D contexts after a piece draw.
// The caller lends the three contexts until the scope ends on the same thread.
// Restoration also preserves an absent context.
#pragma once

#include <imgui.h>
#include <implot.h>
#include <implot3d.h>

namespace caliper_ui {

class UiPanelHost;

class UiPieceContextScope {
public:
    UiPieceContextScope() = default;
    explicit UiPieceContextScope(const UiPanelHost& host) { select(host); }
    ~UiPieceContextScope() { restore(); }

    UiPieceContextScope(const UiPieceContextScope&) = delete;
    UiPieceContextScope& operator=(const UiPieceContextScope&) = delete;

    void select(const UiPanelHost& host) const;
    void restore() const;

    ImGuiContext* const imgui = ImGui::GetCurrentContext();
    ImPlotContext* const implot = ImPlot::GetCurrentContext();
    ImPlot3DContext* const implot3d = ImPlot3D::GetCurrentContext();
};

}  // namespace caliper_ui
