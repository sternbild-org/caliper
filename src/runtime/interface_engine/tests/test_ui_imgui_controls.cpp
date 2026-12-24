// The two item strips share the hit area of their items. Only tabs can use a stored selection.
#include "runtime/interface_engine/ui_imgui_controls.h"

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_imgui.h"

#include <doctest/doctest.h>
#include <imgui.h>

#include <optional>
#include <string>
#include <vector>

TEST_CASE("an empty item strip has no control rectangle") {
    const caliper_ui::UiLookColors look;
    const auto tabs = caliper_ui::controls::tabs(look, "tabs", {}, 2, false);
    const auto segments = caliper_ui::controls::segmented(look, "choice", {}, 2);
    for (const auto& result : {tabs, segments}) {
        CHECK(result.active == 1);
        CHECK_FALSE(result.changed);
        CHECK_FALSE(result.bounds.has_value());
    }
}

TEST_CASE("tabs use the stored index and segments clamp the supplied index") {
    auto* previous = ImGui::GetCurrentContext();
    auto* context = ImGui::CreateContext();
    ImGui::SetCurrentContext(context);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.DisplaySize = ImVec2(640, 480);
    ImGui::NewFrame();
    ImGui::SetNextWindowSize(ImVec2(480, 360));
    ImGui::Begin("controls");

    const caliper_ui::UiLookColors look;
    const std::vector<std::string> items{"One", "Two"};
    ImGui::PushID("tabs");
    ImGui::GetStateStorage()->SetInt(ImGui::GetID("##tabs_selected"), 2);
    ImGui::PopID();
    const auto tabs = caliper_ui::controls::tabs(look, "tabs", items, std::nullopt, false);
    const auto segments = caliper_ui::controls::segmented(look, "choice", items, 0);
    CHECK(tabs.active == 2);
    CHECK(segments.active == 1);
    CHECK_FALSE(tabs.changed);
    CHECK_FALSE(segments.changed);
    CHECK(tabs.bounds.has_value());
    CHECK(segments.bounds.has_value());
    if (tabs.bounds && segments.bounds)
        CHECK(tabs.bounds->GetWidth() > segments.bounds->GetWidth());

    caliper_ui::UiInputTextOptions options;
    options.max_length = 2;
    const auto edit = caliper_ui::controls::input_text("panel", "text", "a\xc3\xa9", options);
    CHECK(edit.first == "a");
    CHECK_FALSE(edit.second);

    ImGui::End();
    ImGui::EndFrame();
    ImGui::DestroyContext(context);
    ImGui::SetCurrentContext(previous);
}
