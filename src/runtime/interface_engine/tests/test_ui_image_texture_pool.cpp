// Check the source leases that each frame keeps while its textures are in use.
#include "runtime/interface_engine/ui_image_texture_pool.h"

#include "runtime/interface_engine/ui_imgui.h"
#include "../../../../tests/support/interface_engine/headless_imgui.h"
#include "../../../../tests/support/interface_engine/imgui_error_counter.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using caliper_ui::test::HeadlessImGui;
using caliper_ui::test::ImGuiErrorCounter;

TEST_CASE("image leases follow the displayed and pending frames independently") {
    caliper_ui::UiImageTexturePool pool;
    const auto pin = [&](bool keep) {
        auto image = std::make_shared<int>(0);
        pool.begin_frame();
        pool.retain_source_texture(image);
        pool.end_frame(keep, true);
        return std::weak_ptr<int>(image);
    };
    const auto shown = pin(false);
    const auto first_bank = pool.source_texture_bank();
    const auto discarded = pin(true);
    CHECK(pool.source_texture_bank() != first_bank);
    CHECK_FALSE(shown.expired());
    CHECK_FALSE(discarded.expired());
    pool.discard_pending();
    CHECK(discarded.expired());
    CHECK_FALSE(shown.expired());
    const auto next = pin(true);
    pool.promote_pending();
    CHECK(shown.expired());
    CHECK_FALSE(next.expired());
    pool.unpin_all();
    CHECK(next.expired());
}

TEST_CASE("ui_piece: texture retirement survives pool destruction until backend completion") {
    HeadlessImGui ui(true);
    ui.new_frame();
    auto pool = std::make_unique<caliper_ui::UiImageTexturePool>();
    const std::uint32_t pixels[4] = {0xff112233, 0xff112233, 0xff112233, 0xff112233};
    ImTextureData* texture = pool->acquire(2, 2, pixels);
    REQUIRE(texture != nullptr);
    texture->SetTexID(123);
    texture->SetStatus(ImTextureStatus_OK);
    ui.end_frame();
    pool.reset();
    CHECK(ImGui::GetCurrentContext()->UserTextures.contains(texture));
    CHECK(texture->WantDestroyNextFrame);
    ui.new_frame();
    ui.end_frame();
    REQUIRE(texture->Status == ImTextureStatus_WantDestroy);
    // The renderer completes destruction after the pool no longer exists.
    texture->SetTexID(ImTextureID_Invalid);
    texture->SetStatus(ImTextureStatus_Destroyed);
    ui.new_frame();
    CHECK_FALSE(ImGui::GetCurrentContext()->UserTextures.contains(texture));
    ui.end_frame();
}

TEST_CASE("ui_piece: pooled image textures stay intact while pinned by last_good_frame and do not duplicate on unwind") {
    HeadlessImGui ui(/*renderer_has_textures=*/true);
    ImGuiErrorCounter errors;
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();

    const std::string src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        local t = sources.tensor("img")
        if t == nil then
            return
        end
        ui.image("img256", t, { width = 256, height = 256, colormap = "greys", min = 0.0, max = 1.0 })
        if ctx.frame == 2 then
            local _big = buffer.create(65 * 1024 * 1024)
        end
    end,
}
)luau";

    auto find_user_image_tex = [](const ImDrawData* dd) -> ImTextureData* {
        if (!dd)
            return nullptr;
        for (int i = 0; i < dd->CmdListsCount; ++i) {
            const ImDrawList* dl = dd->CmdLists[i];
            if (!dl)
                continue;
            for (int c = 0; c < dl->CmdBuffer.Size; ++c) {
                const ImDrawCmd& cmd = dl->CmdBuffer[c];
                if (cmd.ElemCount > 0 && cmd.TexRef._TexData != nullptr &&
                    cmd.TexRef._TexData->Width == 256 && cmd.TexRef._TexData->Height == 256) {
                    return cmd.TexRef._TexData;
                }
            }
        }
        return nullptr;
    };

    caliper_ui::UiFrameLimits lim;

    caliper_ui::UiPanelHost host;
    host.set_piece("prog_img_pool_safe", "sha256:img_pool_safe", src, lim);
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

    // Frame 1: solid black 256x256 image (greys(0.0) == 0xFF000000).
    caliper_ui::UiTensorData t1;
    t1.shape = {256, 256};
    t1.dtype = "f32";
    t1.values.assign(256u * 256u, 0.0);

    ui.new_frame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(480.0f, 480.0f));
    ImGui::Begin("Pool Safety Host");
    caliper_ui::UiFrameInput in1;
    in1.frame = 1;
    in1.tensors["img"] = t1;
    auto out1 = host.draw(ImVec2(10.0f, 20.0f), ImVec2(320.0f, 340.0f), in1, look);
    ImGui::End();
    ui.end_frame();
    REQUIRE(out1.error.ok());
    REQUIRE(out1.loading);
    ui.new_frame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(480.0f, 480.0f));
    ImGui::Begin("Pool Safety Host");
    out1 = host.draw(ImVec2(10.0f, 20.0f), ImVec2(320.0f, 340.0f), in1, look);
    ImGui::End();
    ui.end_frame();
    REQUIRE_FALSE(out1.loading);

    ImTextureData* tex1 = find_user_image_tex(ImGui::GetDrawData());
    REQUIRE(tex1 != nullptr);
    std::uint32_t px1 = 0;
    std::memcpy(&px1, tex1->GetPixels(), sizeof(px1));
    CHECK(px1 == 0xFF000000u);

    // Frame 2: attempts to draw solid white 256x256 (greys(1.0) == 0xFFFFFFFF) then trips
    // the memory guard and replays last_good_frame before the deferred retry.
    // Expect: pinned tex1 still holds 0xFF000000, with one tentative texture.
    caliper_ui::UiTensorData t2;
    t2.shape = {256, 256};
    t2.dtype = "f32";
    t2.values.assign(256u * 256u, 1.0);

    const int textures_before_f2 = ImGui::GetPlatformIO().Textures.Size;
    ui.new_frame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(480.0f, 480.0f));
    ImGui::Begin("Pool Safety Host");
    caliper_ui::UiFrameInput in2;
    in2.frame = 2;
    in2.tensors["img"] = t2;
    const auto out2 = host.draw(ImVec2(10.0f, 20.0f), ImVec2(320.0f, 340.0f), in2, look);
    ImGui::End();
    ui.end_frame();

    CHECK_FALSE(out2.retried_after_gc);
    CHECK(out2.kept_last_good_frame);
    CHECK_FALSE(out2.error_card);
    ImTextureData* tex2 = find_user_image_tex(ImGui::GetDrawData());
    REQUIRE(tex2 == tex1);
    std::uint32_t px2 = 0;
    std::memcpy(&px2, tex2->GetPixels(), sizeof(px2));
    CHECK(px2 == 0xFF000000u);
    CHECK(ImGui::GetPlatformIO().Textures.Size <= textures_before_f2 + 1);
    CHECK_MESSAGE(errors.count == 0, errors.first_message);
}

TEST_CASE("ui_piece: source fallback shares the image pool and preserves pinned pixels") {
    HeadlessImGui ui(true);
    caliper_ui::UiImageTexturePool pool;
    std::vector<float> data(64, 0.0f);
    caliper_ui::UiSourceImageRequest req;
    req.source.source_id = "map";
    req.source.serial = 1;
    req.source.shape = {8, 8};
    req.source.dtype = caliper_ui::UiRawDType::f32;
    req.source.data = reinterpret_cast<const std::uint8_t*>(data.data());
    req.source.byte_len = data.size() * sizeof(float);
    req.colormap = "greys";
    req.min_val = 0;
    req.max_val = 1;
    int w = 0, h = 0;
    pool.begin_frame();
    ImTextureData* good = pool.resolve("map", req, &w, &h);
    REQUIRE(good != nullptr);
    CHECK(w == 8);
    CHECK(h == 8);
    const auto original = *static_cast<const std::uint32_t*>(good->GetPixels());
    pool.end_frame(false, true);
    const auto bank = pool.source_texture_bank();

    std::fill(data.begin(), data.end(), 1.0f);
    req.source.serial = 2;
    pool.begin_frame();
    ImTextureData* tentative = pool.resolve("map", req, &w, &h);
    REQUIRE(tentative != nullptr);
    CHECK(tentative != good);
    CHECK(*static_cast<const std::uint32_t*>(good->GetPixels()) == original);
    CHECK(*static_cast<const std::uint32_t*>(tentative->GetPixels()) != original);

    // A failed attempt resets use flags and keeps the committed bank.
    pool.begin_frame();
    CHECK(pool.resolve("map", req, &w, &h) == tentative);
    pool.end_frame(true, false);
    CHECK(pool.source_texture_bank() == bank);
    CHECK(*static_cast<const std::uint32_t*>(good->GetPixels()) == original);

    // A direct RGBA image can reuse that same tentative allocation.
    pool.begin_frame();
    std::vector<std::uint32_t> pixels(64, 0xFF336699);
    CHECK(pool.acquire(8, 8, pixels.data()) == tentative);
    pool.begin_frame();
    CHECK(pool.resolve("map", req, &w, &h) == tentative);
    CHECK(*static_cast<const std::uint32_t*>(tentative->GetPixels()) != pixels.front());
}

TEST_CASE("ui_piece: upload promotion releases previous texture pins") {
    HeadlessImGui ui(true);
    caliper_ui::UiImageTexturePool pool;
    auto shown = std::make_shared<int>(1);
    std::weak_ptr<int> retired = shown;
    pool.begin_frame();
    pool.retain_source_texture(shown);
    pool.end_frame(false, true);
    shown.reset();
    pool.begin_frame();
    pool.retain_source_texture(std::make_shared<int>(2));
    pool.end_frame(true, true);
    CHECK_FALSE(retired.expired());
    pool.promote_pending();
    CHECK(retired.expired());
}
