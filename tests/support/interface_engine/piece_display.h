// One ImGui and ImPlot display of 960 by 640 points. Its frame ends without a render, thus a case that reads the
// draw data renders the frame itself.
#pragma once

#include <imgui.h>
#include <imgui_internal.h>
#include <implot.h>

namespace caliper_ui::test {

struct PieceDisplay {
    ImGuiContext* imgui = nullptr;
    ImPlotContext* implot = nullptr;

    PieceDisplay() {
        imgui = ImGui::CreateContext();
        implot = ImPlot::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.DisplaySize = ImVec2(960.0f, 640.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.ConfigErrorRecoveryEnableAssert = false;
        io.ConfigErrorRecoveryEnableTooltip = false;
        io.ConfigErrorRecoveryEnableDebugLog = false;

        unsigned char* pixels = nullptr;
        int w = 0;
        int h = 0;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
        io.Fonts->SetTexID(static_cast<ImTextureID>(1));
    }

    ~PieceDisplay() {
        if (ImGui::GetCurrentContext() && ImGui::GetCurrentContext()->WithinFrameScope)
            ImGui::EndFrame();
        ImPlot::DestroyContext(implot);
        ImGui::DestroyContext(imgui);
    }

    void new_frame() { ImGui::NewFrame(); }

    void end_frame() {
        ImGui::EndFrame();
    }
};

}  // namespace caliper_ui::test
