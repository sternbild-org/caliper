// Page capture keeps the draw commands that belong to the instrument.
#include "app/pages/page_capture.h"
#include "support/headless_page_ui.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

using caliper_host::PageCapture;
using caliper_test::HeadlessPageUi;

TEST_CASE("a page capture keeps the filter of an image and drops the callbacks that can draw") {
    HeadlessPageUi ui;
    const ImDrawCallback nearest = [](const ImDrawList*, const ImDrawCmd*) { FAIL("no renderer"); };
    const ImDrawCallback linear = [](const ImDrawList*, const ImDrawCmd*) { FAIL("no renderer in this test"); };
    const ImDrawCallback draws = [](const ImDrawList*, const ImDrawCmd*) { FAIL("a callback that draws"); };
    ImGui::GetPlatformIO().DrawCallback_SetSamplerNearest = nearest;
    ImGui::GetPlatformIO().DrawCallback_SetSamplerLinear = linear;
    constexpr ImTextureID image = 7;
    PageCapture capture;
    ui.frame([&] {
        auto* dl = ImGui::GetBackgroundDrawList();
        {
            PageCapture::Scope content(&capture);
            dl->AddCallback(nearest, nullptr);
            dl->AddImage(image, {10, 10}, {90, 90});
            dl->AddCallback(linear, nullptr);
            dl->AddCallback(draws, nullptr);
        }
        // This list has no part of the page.
        ImGui::GetForegroundDrawList()->AddCallback(nearest, nullptr);
    });
    const auto* page = capture.compose(*ImGui::GetDrawData());
    REQUIRE(page->CmdLists.Size == 1);
    const auto& commands = page->CmdLists[0]->CmdBuffer;
    REQUIRE(commands.Size == 3);
    CHECK(commands[0].UserCallback == nearest);
    CHECK(commands[1].TexRef.GetTexID() == image);
    CHECK(commands[2].UserCallback == linear);
}

TEST_CASE("a page capture has the tab bar of a floating group with page content and no other group") {
    HeadlessPageUi ui;
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    // Two floating groups of two windows. Only the views belong to the page.
    ImGuiID groups[2] = {};
    const auto window = [&](const char* name, int group) {
        ImGui::SetNextWindowDockID(groups[group]);
        if (ImGui::Begin(name)) ImGui::TextUnformatted(name);
        ImGui::End();
    };
    const auto draw = [&](PageCapture* capture) {
        ui.frame([&] {
            for (int i = 0; i < 2; ++i) {
                if (groups[i]) continue;
                groups[i] = ImGui::DockBuilderAddNode();
                ImGui::DockBuilderSetNodePos(groups[i], ImVec2(100.0f + 600.0f * float(i), 100.0f));
                ImGui::DockBuilderSetNodeSize(groups[i], ImVec2(400.0f, 300.0f));
            }
            {
                PageCapture::Scope content(capture);
                window("view a", 0);
                window("view b", 0);
            }
            window("person a", 1);
            window("person b", 1);
        });
    };
    // The number of drawn points in the tab bar of a group.
    const auto tab_bar = [&](const ImDrawData& data, int group) {
        const auto* node = ImGui::DockBuilderGetNode(groups[group]);
        int points = 0;
        if (!node || !node->TabBar) return points;
        for (const auto* list : data.CmdLists)
            for (const auto& cmd : list->CmdBuffer)
                for (unsigned i = cmd.IdxOffset; i < cmd.IdxOffset + cmd.ElemCount; ++i)
                    points += node->TabBar->BarRect.Contains(list->VtxBuffer[cmd.VtxOffset + list->IdxBuffer[i]].pos);
        return points;
    };
    do draw(nullptr);
    while (!tab_bar(*ImGui::GetDrawData(), 0) || !tab_bar(*ImGui::GetDrawData(), 1));
    PageCapture capture;
    draw(&capture);
    const auto& window_data = *ImGui::GetDrawData();
    const auto& page = *capture.compose(window_data);
    CHECK(tab_bar(page, 0) == tab_bar(window_data, 0));
    CHECK(tab_bar(page, 1) == 0);
}
