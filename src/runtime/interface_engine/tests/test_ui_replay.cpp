// A kept frame draws again with the font atlas texture that its commands sample.
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_piece_context_scope.h"
#include "../../../../tests/support/interface_engine/headless_imgui.h"
#include "../../../../tests/support/interface_engine/imgui_error_counter.h"
#include "../../../../tests/support/interface_engine/test_clock.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string_view>
#include <tuple>
#include <utility>

using caliper_ui::test::draw_data_has_color;
using caliper_ui::test::HeadlessImGui;
using caliper_ui::test::ImGuiErrorCounter;

TEST_CASE("ui_piece: a kept frame holds the font atlas texture it samples until it is replaced or removed") {
    // When the atlas grows it asks to destroy the texture it replaced, and Dear ImGui frees that texture once the
    // backend destroyed it. A kept frame draws its commands again with that texture and its UVs, so the texture
    // must live while a kept frame samples it, and go once no kept frame does. Here the backend destroys a texture
    // as imgui_impl_wgpu and imgui_impl_metal do: in WantDestroy with UnusedFrames > 0.
    ScopedUiClock clock(1);
    HeadlessImGui ui(/*renderer_has_textures=*/true);
    ImGuiErrorCounter errors;
    caliper_ui::UiFrameLimits lim;
    lim.quality_frame_ms = 0.000001;
    auto host = std::make_unique<caliper_ui::UiPanelHost>();
    host->set_piece("atlas_hold", "h", R"luau(
return {draw = function(ctx: UiContext)
    ui.text("Kept frame " .. tostring(ctx.frame))
    if ctx.frame == 5 then
        local _big = buffer.create(65 * 1024 * 1024)
    end
end}
)luau", lim);
    REQUIRE_MESSAGE(host->diagnostic().ok(), host->diagnostic().message);
    auto sampled_texture = []() -> ImTextureData* {
        for (const auto* list : ImGui::GetDrawData()->CmdLists) {
            if (!list->_OwnerName || std::string_view(list->_OwnerName).find("##ui_piece_body") == std::string_view::npos)
                continue;
            for (const auto& cmd : list->CmdBuffer)
                if (cmd.ElemCount > 0 && cmd.TexRef._TexData) return cmd.TexRef._TexData;
        }
        return nullptr;
    };
    const auto& destination_textures = ImGui::GetCurrentContext()->UserTextures;
    caliper_ui::UiPanelDrawOutput out;
    // One frame: the piece, when there is one and it draws, then the backend's texture requests.
    auto frame = [&](std::uint64_t n, ImTextureData* grow_from = nullptr, bool draw_piece = true) {
        ui.new_frame();
        if (grow_from) {
            caliper_ui::UiPieceContextScope piece(*host);
            ImFontAtlas* atlas = ImGui::GetIO().Fonts;
            ImTextureData* old_atlas = atlas->TexData;
            CHECK(grow_from->UniqueID == old_atlas->UniqueID);
            ImFontAtlasTextureGrow(atlas);
            REQUIRE(atlas->TexData != old_atlas);
        }
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(640, 480));
        ImGui::Begin("Atlas Hold");
        if (host && draw_piece) {
            caliper_ui::UiFrameInput input;
            input.frame = n;
            out = host->draw(ImVec2(20, 30), ImVec2(320, 260), input, {});
        }
        ImGui::End();
        ImGui::Render();
        for (ImTextureData* texture : ImGui::GetPlatformIO().Textures) {
            if (texture->Status == ImTextureStatus_WantCreate || texture->Status == ImTextureStatus_WantUpdates) {
                texture->SetTexID(static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(texture)));
                texture->SetStatus(ImTextureStatus_OK);
            } else if (texture->Status == ImTextureStatus_WantDestroy && texture->UnusedFrames > 0) {
                texture->SetTexID(ImTextureID_Invalid);
                texture->SetStatus(ImTextureStatus_Destroyed);
            }
        }
    };
    auto samples = [](const ImTextureData* texture) {
        int n = 0;
        for (const ImDrawList* list : ImGui::GetDrawData()->CmdLists)
            for (const ImDrawCmd& cmd : list->CmdBuffer)
                n += cmd.ElemCount > 0 && cmd.TexRef._TexData == texture;
        return n;
    };

    frame(1);
    // The atlas grows while the piece keeps frame 1's cached draw list; frames 3 and 4 pass the frame at which the
    // backend would destroy and NewFrame would free the replaced texture without the hold.
    ImTextureData* first = sampled_texture();
    REQUIRE(first != nullptr);
    frame(2, first, /*draw_piece=*/false);
    frame(3, nullptr, /*draw_piece=*/false);
    frame(4, nullptr, /*draw_piece=*/false);
    // Frame 5 trips the heap guard and replays the kept frame after the free frame: every drawn command must still
    // reference a texture listed by Dear ImGui, and the replayed frame still samples the replaced texture.
    frame(5);
    CHECK(out.kept_last_good_frame);
    CHECK(destination_textures.contains(first));
    if (destination_textures.contains(first)) CHECK(first->Status == ImTextureStatus_OK);
    int stale = 0;
    for (const ImDrawList* list : ImGui::GetDrawData()->CmdLists)
        for (const ImDrawCmd& cmd : list->CmdBuffer)
            if (cmd.ElemCount > 0 && cmd.TexRef._TexData)
                stale += !ImGui::GetPlatformIO().Textures.contains(cmd.TexRef._TexData);
    CHECK(stale == 0);
    CHECK(samples(first) > 0);
    // A good frame replaces the kept one; the texture's destroy request returns, the backend destroys it, and the
    // atlas lets it go.
    frame(6);
    CHECK_FALSE(out.kept_last_good_frame);
    for (std::uint64_t n = 7; n <= 8; ++n) frame(n);
    ImTextureData* second = sampled_texture();
    REQUIRE(second != nullptr);
    ui.new_frame();
    CHECK_FALSE(destination_textures.contains(first));
    ImGui::EndFrame();

    // A piece that is removed while its kept frame holds a replaced texture lets that texture go too. The atlas
    // grows in a frame where the piece does not draw, so its kept frame (of frame 8) still samples the old texture.
    frame(9, second, /*draw_piece=*/false);
    frame(10, nullptr, /*draw_piece=*/false);
    CHECK(destination_textures.contains(second));
    if (destination_textures.contains(second)) CHECK(second->Status == ImTextureStatus_OK);
    host.reset();
    for (std::uint64_t n = 11; n <= 12; ++n) frame(n);
    ui.new_frame();
    CHECK_FALSE(destination_textures.contains(second));
    ImGui::EndFrame();
    CHECK_MESSAGE(errors.count == 0, errors.first_message);
}

TEST_CASE("ui_piece: a candidate frame that waits for its uploads draws with the atlas texture it sampled") {
    // The path of the browser failure: a piece's candidate frame waits for its uploads while the atlas grows, and is
    // shown when they finish, after the frame at which the replaced texture would have been freed. Every command
    // that the shown frame draws must sample a texture that Dear ImGui still lists.
    struct UploadProvider final : caliper_ui::UiSceneProvider {
        bool complete = false;
        std::function<bool()> end_panel_frame() override { return [this] { return complete; }; }
        BeginResult begin_viewport(std::string_view, std::string_view, ImVec2, ImVec2,
            const caliper_ui::UiSceneOpts&, const caliper_ui::UiCanvasInput&,
            const caliper_ui::UiLookColors&) override { return {}; }
        void stage_points(std::string_view, const caliper_ui::UiScenePoints&) override {}
        void stage_lines(std::string_view, const caliper_ui::UiSceneLines&) override {}
        std::pair<float, float> world_to_pixels(double, double, double) const override { return {}; }
        std::tuple<double, double, double> pixels_to_world(float, float, double) const override { return {}; }
        caliper_ui::UiSceneInput finish_viewport(ImDrawList*) override { return {}; }
        void abort_viewport() override {}
    } provider;
    HeadlessImGui ui(/*renderer_has_textures=*/true);
    caliper_ui::UiPanelHost host;
    host.set_scene_provider(&provider);
    host.set_piece("upload_atlas", "upload_atlas", R"luau(
--!strict
return { draw = function(ctx: UiContext): ()
    canvas.begin("candidate", 200, 120)
    canvas.rect_filled(10, 10, 80, 40, 0xFF228844)
    canvas.text(20, 70, "Candidate Label", theme.text)
    canvas.finish()
end }
)luau");
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
    const auto& destination_textures = ImGui::GetCurrentContext()->UserTextures;
    caliper_ui::UiFrameInput input;
    input.bound_sources = {{"texture", "texture", caliper::SourceState::ready, 4}};
    auto frame = [&](bool grow) {
        ui.new_frame();
        ImTextureData* replaced = nullptr;
        if (grow) {
            caliper_ui::UiPieceContextScope piece(host);
            ImFontAtlas* atlas = ImGui::GetIO().Fonts;
            ImTextureData* old_atlas = atlas->TexData;
            bool sampled = false;
            for (const ImDrawList* list : ImGui::GetDrawData()->CmdLists)
                for (const auto& cmd : list->CmdBuffer)
                    sampled |= cmd.ElemCount > 0 && cmd.TexRef._TexData == old_atlas;
            REQUIRE(sampled);
            for (auto* texture : destination_textures) {
                if (texture->UniqueID != old_atlas->UniqueID) continue;
                REQUIRE(replaced == nullptr);
                replaced = texture;
            }
            REQUIRE(replaced != nullptr);
            ImFontAtlasTextureGrow(atlas);
            REQUIRE(atlas->TexData != old_atlas);
        }
        ImGui::Begin("Upload Atlas");
        const auto out = host.draw(ImVec2(20, 30), ImVec2(620, 450), input, caliper_ui::sternbild_ui_look());
        ImGui::End();
        ImGui::Render();
        for (ImTextureData* texture : ImGui::GetPlatformIO().Textures) {
            if (texture->Status == ImTextureStatus_WantCreate || texture->Status == ImTextureStatus_WantUpdates) {
                texture->SetTexID(static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(texture)));
                texture->SetStatus(ImTextureStatus_OK);
            } else if (texture->Status == ImTextureStatus_WantDestroy && texture->UnusedFrames > 0) {
                texture->SetTexID(ImTextureID_Invalid);
                texture->SetStatus(ImTextureStatus_Destroyed);
            }
        }
        return std::make_pair(out, replaced);
    };
    CHECK(frame(false).first.loading);   // the candidate waits for its uploads
    ImTextureData* first = frame(true).second;
    for (int n = 0; n < 3; ++n) CHECK(frame(false).first.loading);
    provider.complete = true;
    const auto shown = frame(false).first;
    CHECK_FALSE(shown.loading);
    CHECK(draw_data_has_color(ImGui::GetDrawData(), 0xFF228844u));
    // The shown frame's text samples the texture it was drawn with, which is still listed.
    int stale = 0, sampled = 0;
    for (const ImDrawList* list : ImGui::GetDrawData()->CmdLists)
        for (const ImDrawCmd& cmd : list->CmdBuffer) {
            if (cmd.ElemCount == 0 || !cmd.TexRef._TexData) continue;
            stale += !ImGui::GetPlatformIO().Textures.contains(cmd.TexRef._TexData);
            sampled += cmd.TexRef._TexData == first;
        }
    CHECK(stale == 0);
    CHECK(sampled > 0);
}
