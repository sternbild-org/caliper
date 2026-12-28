// One host window for the panels of a test, with the ImGui, ImPlot and ImPlot3D contexts of its thread.
#pragma once

#include "runtime/interface_engine/ui_imgui.h"

#include <imgui_internal.h>
#include <implot.h>
#include <implot3d.h>

#include <string_view>
#include <vector>

namespace caliper_ui::test {

struct PanelSurface {
    std::vector<ImGuiPlatformImeData> ime_requests;

    explicit PanelSurface(bool renderer_has_textures = true) {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImPlot3D::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = {520, 320};
        io.DeltaTime = 1.0f / 60.0f;
        if (renderer_has_textures) {
            io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
        } else {
            unsigned char* pixels = nullptr;
            int width = 0, height = 0;
            io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
            io.Fonts->SetTexID(static_cast<ImTextureID>(1));
        }
        ImGuiPlatformIO& platform = ImGui::GetPlatformIO();
        platform.Platform_ImeUserData = this;
        platform.Platform_SetImeDataFn = [](ImGuiContext* context, ImGuiViewport*, ImGuiPlatformImeData* data) {
            auto* surface = static_cast<PanelSurface*>(context->PlatformIO.Platform_ImeUserData);
            surface->ime_requests.push_back(*data);
        };
    }

    ~PanelSurface() {
        ImPlot3D::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }

    void begin(ImVec2 pointer, bool down) {
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(pointer.x, pointer.y);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
        ImGui::Begin("##piece_test_surface", nullptr,
            ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove);
    }

    void end(bool upload = true) {
        ImGui::End();
        ImGui::PopStyleVar();
        ImGui::Render();
        if (!upload) return;
        for (auto* texture : ImGui::GetPlatformIO().Textures) {
            if (texture->Status == ImTextureStatus_WantCreate ||
                texture->Status == ImTextureStatus_WantUpdates) {
                texture->SetTexID(reinterpret_cast<ImTextureID>(texture));
                texture->SetStatus(ImTextureStatus_OK);
            } else if (texture->Status == ImTextureStatus_WantDestroy) {
                texture->SetTexID(ImTextureID_Invalid);
                texture->SetStatus(ImTextureStatus_Destroyed);
            }
        }
    }
};

inline bool wrote(const UiPanelDrawOutput& out, std::string_view id) {
    for (const auto& write : out.state_writes)
        if (write.id == id) return true;
    return false;
}

inline bool drew_color(ImU32 color) {
    for (const ImDrawList* list : ImGui::GetDrawData()->CmdLists)
        for (const auto& vertex : list->VtxBuffer)
            if (vertex.col == color) return true;
    return false;
}

inline ImRect popup_clip() {
    ImRect clip;
    ImGuiViewport* viewport = ImGui::GetMainViewport();
    for (const ImDrawList* list : ImGui::GetDrawData()->CmdLists) {
        if (!list->_OwnerName || std::string_view(list->_OwnerName).find("##Combo_") == std::string_view::npos)
            continue;
        for (const auto& command : list->CmdBuffer) {
            if (command.ElemCount == 0) continue;
            ImRect region(command.ClipRect);
            if (region.Min.x == viewport->Pos.x && region.Min.y == viewport->Pos.y &&
                region.GetWidth() == viewport->Size.x && region.GetHeight() == viewport->Size.y)
                continue;
            if (region.GetHeight() > clip.GetHeight()) clip = region;
        }
    }
    return clip;
}

// Draws until `ready` holds, independent of the frame clock. A wait that does not end gets the
// long test notice.
template <class Draw, class Ready>
auto draw_live_until(const Draw& draw, const Ready& ready) {
    auto output = draw();
    while (!ready(output)) output = draw();
    return output;
}

}  // namespace caliper_ui::test
