// A headless ImGui and ImPlot display for the tests of a panel host. Each test owns its display on one thread.
#pragma once

#include "runtime/interface_engine/ui_imgui.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <implot.h>

#include <cstdint>

namespace caliper_ui::test {

struct HeadlessImGui {
    ImGuiContext* imgui_ctx = nullptr;
    ImPlotContext* implot_ctx = nullptr;

    explicit HeadlessImGui(bool renderer_has_textures = false) {
        imgui_ctx = ImGui::CreateContext();
        ImGui::SetCurrentContext(imgui_ctx);
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(800.0f, 600.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.IniFilename = nullptr;
        io.Fonts->AddFontDefault();
        if (renderer_has_textures) {
            io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        } else {
            io.Fonts->Build();
        }
        implot_ctx = ImPlot::CreateContext();
        ImPlot::SetCurrentContext(implot_ctx);
    }

    ~HeadlessImGui() {
        if (implot_ctx)
            ImPlot::DestroyContext(implot_ctx);
        if (imgui_ctx)
            ImGui::DestroyContext(imgui_ctx);
    }

    void new_frame() {
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(800.0f, 600.0f);
        io.DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
    }

    void end_frame() {
        ImGui::Render();
        for (ImTextureData* texture : ImGui::GetPlatformIO().Textures) {
            if (texture->Status == ImTextureStatus_WantCreate || texture->Status == ImTextureStatus_WantUpdates) {
                texture->SetTexID(static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(texture)));
                texture->SetStatus(ImTextureStatus_OK);
            }
        }
    }
};

inline bool draw_data_has_color(const ImDrawData* dd, ImU32 color) {
    if (!dd)
        return false;
    for (int i = 0; i < dd->CmdListsCount; ++i) {
        const ImDrawList* dl = dd->CmdLists[i];
        if (!dl)
            continue;
        for (int v = 0; v < dl->VtxBuffer.Size; ++v) {
            if (dl->VtxBuffer[v].col == color)
                return true;
        }
    }
    return false;
}

inline UiPanelDrawOutput draw_memory_frame(HeadlessImGui& ui, UiPanelHost& host, std::uint64_t frame,
                                           const UiLookColors& look) {
    ui.new_frame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f));
    ImGui::Begin("Memory Guard Host");
    UiFrameInput in;
    in.panel_id = "p_mem";
    in.frame = frame;
    const auto out = host.draw(ImVec2(10.0f, 20.0f), ImVec2(620.0f, 460.0f), in, look);
    ImGui::End();
    ui.end_frame();
    return out;
}

}  // namespace caliper_ui::test
