// The two item strips share the hit area of their items. Only tabs can use a stored selection.
#include "runtime/interface_engine/ui_imgui_controls.h"

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_imgui.h"

#include "../../../../tests/support/interface_engine/imgui_frame.h"

#include <doctest/doctest.h>
#include <imgui.h>

#include <optional>
#include <string>
#include <utility>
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

TEST_CASE("a strip that is wider than its line continues on the next line") {
    caliper_ui::test::ImGuiFrame frame;
    const caliper_ui::UiLookColors look;
    const std::vector<std::string> items{"First", "Second", "Third", "Fourth"};
    const float height = ImGui::GetFrameHeight();
    const auto draw = [&](float line, bool tabs, const char* label) {
        ImGui::BeginChild(label, ImVec2(line, 60.0f));
        const auto result = tabs ? caliper_ui::controls::tabs(look, label, items, 1, false)
                                 : caliper_ui::controls::segmented(look, label, items, 1);
        const ImVec2 size = ImGui::GetItemRectSize();    // the strip and its label
        ImGui::EndChild();
        REQUIRE(result.bounds.has_value());
        return std::pair{*result.bounds, size};
    };
    const float segments = caliper_ui::controls::segmented_width(look, items);
    CHECK(draw(segments, false, "##one line").first.GetSize().x == segments);
    CHECK(draw(segments, false, "##one line").first.GetHeight() == height);
    const auto [bounds, size] = draw(segments - 1.0f, false, "##two lines");
    CHECK(bounds.GetWidth() < segments);
    CHECK(bounds.GetHeight() == 2.0f * height);
    CHECK(size.y == 2.0f * height);
    // The label is an item of the strip. It shows complete below the segments.
    const auto [strip, labeled] = draw(segments, false, "Label");
    CHECK(strip.GetHeight() == height);
    CHECK(labeled.y == doctest::Approx(2.0f * height));
    CHECK(labeled.x == segments);

    const float tabs = caliper_ui::controls::tabs_width(look, items);
    const float tab_height = draw(tabs, true, "tabs").first.GetHeight();
    CHECK(draw(tabs - 1.0f, true, "more lines of tabs").first.GetHeight() == 2.0f * tab_height);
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
