#pragma once
// A Dear ImGui surface with no GPU device for the live panels of the Stroke Evidence tests. Each frame completes the
// texture requests of its draw data.
#include "runtime/interface_engine/ui_piece_context_scope.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <implot.h>
#include <implot3d.h>

#include <chrono>
#include <thread>

namespace stroke_test {

struct Surface {
    caliper_ui::UiPieceContextScope restore;

    Surface() {
        ImGui::SetCurrentContext(ImGui::CreateContext());
        ImPlot::SetCurrentContext(ImPlot::CreateContext());
        ImPlot3D::SetCurrentContext(ImPlot3D::CreateContext());
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = {520, 320};
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
    }
    ~Surface() {
        ImPlot3D::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }

    template<class Draw>
    bool frame(Draw draw) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        ImGui::Begin("Pen", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
        const bool done = draw();
        ImGui::End();
        ImGui::Render();
        for (auto* t : ImGui::GetPlatformIO().Textures) {
            if (t->Status == ImTextureStatus_WantCreate || t->Status == ImTextureStatus_WantUpdates) {
                t->SetTexID(reinterpret_cast<ImTextureID>(t));
                t->SetStatus(ImTextureStatus_OK);
            } else if (t->Status == ImTextureStatus_WantDestroy) {
                t->SetTexID(ImTextureID_Invalid);
                t->SetStatus(ImTextureStatus_Destroyed);
            }
        }
        return done;
    }

    template<class Draw>
    void until(Draw draw) {
        // Same hang guard as the native private-context fixture. Readiness
        // comes from the uploads and worker output, independent of frame time.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        do {
            if (frame(draw)) return;
            std::this_thread::yield();
        } while (std::chrono::steady_clock::now() < deadline);
        FAIL("The live panels did not reach the requested state");
    }

    static bool drew(ImU32 color, float left = 0) {
        for (const auto* list : ImGui::GetDrawData()->CmdLists)
            for (const auto& vertex : list->VtxBuffer)
                if (vertex.col == color && vertex.pos.x >= left) return true;
        return false;
    }
};

}  // namespace stroke_test
