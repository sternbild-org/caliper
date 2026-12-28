// One headless ImGui frame for piece tests. The caller retains its own context and files.
#pragma once

#include <imgui.h>

namespace caliper_ui::test {

class ImGuiFrame {
public:
    ImGuiFrame() {
        ImGui::SetCurrentContext(context_);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DisplaySize = ImVec2(640, 480);
        ImGui::NewFrame();
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("piece");
    }

    ImGuiFrame(const ImGuiFrame&) = delete;
    ImGuiFrame& operator=(const ImGuiFrame&) = delete;

    ~ImGuiFrame() {
        ImGui::End();
        ImGui::EndFrame();
        ImGui::DestroyContext(context_);
        ImGui::SetCurrentContext(previous_);
    }

private:
    ImGuiContext* previous_ = ImGui::GetCurrentContext();
    ImGuiContext* context_ = ImGui::CreateContext();
};

}  // namespace caliper_ui::test
