#pragma once
// A Dear ImGui context of its own for tests that draw a panel or a page with no GPU device. It loads the house fonts, or it
// shares the atlas of the fonts that the process holds already. Each frame completes the texture requests of its draw
// data. The previous contexts return when the object ends.
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <implot.h>
#include <implot3d.h>

#include <cstdint>
#include <functional>
#include <memory>

namespace blueprint_test {

struct HeadlessDrawUi {
    ImGuiContext* prev_imgui = nullptr;
    ImPlotContext* prev_plot = nullptr;
    ImPlot3DContext* prev_plot3d = nullptr;
    ImGuiContext* ctx = nullptr;
    ImPlotContext* plot = nullptr;
    ImPlot3DContext* plot3d = nullptr;
    ImFontAtlas* shared_atlas = nullptr;
    bool owns_atlas = false;
    bool owns_fonts = false;
    caliper_host::BlueprintLook look;
    std::unique_ptr<caliper_host::BlueprintTextures> textures;

    explicit HeadlessDrawUi(float width = 640.0f, float height = 400.0f) {
        prev_imgui = ImGui::GetCurrentContext();
        prev_plot = ImPlot::GetCurrentContext();
        prev_plot3d = ImPlot3D::GetCurrentContext();
        ImFontAtlas* shared = sternbild::fonts().ok() ? sternbild::fonts().ui->OwnerAtlas : nullptr;
        shared_atlas = shared;
        owns_atlas = (shared == nullptr);
        ctx = ImGui::CreateContext(shared);
        ImGui::SetCurrentContext(ctx);
        plot = ImPlot::CreateContext();
        ImPlot::SetCurrentContext(plot);
        plot3d = ImPlot3D::CreateContext();
        ImPlot3D::SetCurrentContext(plot3d);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
        io.DisplaySize = ImVec2(width, height);
        io.DeltaTime = 1.0f / 60.0f;
        if (!shared) {
            sternbild::FontPaths paths = sternbild::default_font_paths();
            paths.display_font.clear();
            owns_fonts = sternbild::load_fonts(paths);
        } else if (sternbild::fonts().ui) {
            io.FontDefault = sternbild::fonts().ui;
        }
        sternbild::apply_style();
        look = sternbild::fonts().ok() ? caliper_host::house_blueprint_look() : caliper_host::BlueprintLook{};
        textures = std::make_unique<caliper_host::BlueprintTextures>();
        frame([](const ImRect&) {});
    }

    ~HeadlessDrawUi() {
        ImGui::SetCurrentContext(ctx);
        ImPlot::SetCurrentContext(plot);
        ImPlot3D::SetCurrentContext(plot3d);
        textures.reset();
        ImPlot3D::DestroyContext(plot3d);
        ImPlot::DestroyContext(plot);
        if (owns_fonts) sternbild::release_fonts();
        ImGui::DestroyContext(ctx);
        ImGui::SetCurrentContext(prev_imgui);
        ImPlot::SetCurrentContext(prev_plot);
        ImPlot3D::SetCurrentContext(prev_plot3d);
    }

    HeadlessDrawUi(const HeadlessDrawUi&) = delete;
    HeadlessDrawUi& operator=(const HeadlessDrawUi&) = delete;

    void frame(const std::function<void(const ImRect&)>& inside) {
        ImGui::SetCurrentContext(ctx);
        ImPlot::SetCurrentContext(plot);
        ImPlot3D::SetCurrentContext(plot3d);
        textures->collect();
        ImGui::NewFrame();
        const ImVec2 sz = ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(sz);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::Begin("##headless_blueprint_draw", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleVar(2);
        inside(ImRect(ImVec2(0.0f, 0.0f), sz));
        ImGui::End();
        ImGui::Render();
        for (ImTextureData* tex : ImGui::GetPlatformIO().Textures) {
            const bool is_shared_gpu = !owns_atlas && shared_atlas && shared_atlas->TexList.contains(tex);
            if (is_shared_gpu) continue;
            if (tex->Status == ImTextureStatus_WantCreate ||
                tex->Status == ImTextureStatus_WantUpdates) {
                if (tex->TexID == ImTextureID_Invalid)
                    tex->SetTexID(static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(tex)));
                tex->SetStatus(ImTextureStatus_OK);
            } else if (tex->Status == ImTextureStatus_WantDestroy) {
                tex->SetTexID(ImTextureID_Invalid);
                tex->SetStatus(ImTextureStatus_Destroyed);
            }
        }
    }
};

}  // namespace blueprint_test
