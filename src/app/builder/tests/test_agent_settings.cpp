// The window of the inline chat settings: the layout at each size, and the Interface Size control over the desktop zoom.
#include "app/builder/agent_settings.h"

#include "app/shell/desktop_settings.h"
#include "core/names_gen.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "support/agent_settings_fixture.h"

#include <agent/sidecar/key_store.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

using namespace caliper_host;
using namespace settings_test;
namespace agent = caliper_builder::agent;
using nlohmann::json;

TEST_SUITE_BEGIN("settings");

TEST_CASE("agent settings: the layout at two sizes") {
    const std::string dir = tmp_dir("layout");
    agent::MemoryKeyStore keys;
    AgentSettings s;
    AgentSettings::Options o = options_in(dir, &keys);
    o.live_attached = [] { return true; };
    s.start(o);
    s.choose_preset("lmstudio");
    s.set_base_url("http://192.0.2.10:1234/v1");   // two warnings
    const WidgetMeasure measure = [](const std::string& t, WidgetFont) { return 8.0f * (float)t.size(); };
    for (const auto& size : std::vector<std::pair<float, float>>{{1440, 900}, {2560, 1440}, {900, 640}}) {
        const float w = size.first, h = size.second;
        CAPTURE(w);
        const AgentSettingsLayoutInput in = s.layout_input({0, 30, w, h - 60});
        const AgentSettingsLayout L = layout_agent_settings(in, AgentSettingsMetrics::for_text_scale(1.0f), measure);
        const WidgetRect area{0, 30, w, h - 60};
        CHECK(area.contains(L.window));
        CHECK(L.window.w >= std::min(560.0f, area.w - 48));
        if (w >= 1440) CHECK(L.window.w == doctest::Approx(std::round(w * 0.62f)).epsilon(0.01));
        CHECK(L.two_columns == (w >= 1440));
        std::vector<WidgetRect> rects = L.presets;
        for (const auto& r : {L.base_url, L.model, L.list, L.tools, L.vision, L.context, L.probe})
            rects.push_back(r);
        for (const auto& r : L.warnings) rects.push_back(r);
        for (const auto& r : L.tools_buttons) rects.push_back(r);
        for (const auto& r : rects) CHECK(L.window.contains(r));
        // Fields and buttons never overlap one another (a row and its own
        // buttons are drawn over each other on purpose, so rows are left out).
        std::vector<WidgetRect> solid = L.presets;
        for (const auto& r : {L.base_url, L.model, L.list, L.probe}) solid.push_back(r);
        for (const auto& r : L.tools_buttons) solid.push_back(r);
        for (const auto& r : L.vision_buttons) solid.push_back(r);
        for (size_t i = 0; i < solid.size(); ++i)
            for (size_t j = i + 1; j < solid.size(); ++j) CHECK_FALSE(solid[i].overlaps(solid[j]));
        // The capabilities sit beside the model in two columns, under it in one.
        if (L.two_columns) CHECK(L.caps.x >= L.model.right());
        else CHECK(L.caps.y >= L.model.bottom());
        CHECK(L.warnings.size() == 2);
        CHECK(L.note.empty());   // another machine's GPU: no note
        // One placement: the top at 12 % of the work area's height, whatever
        // the content, while it fits.
        AgentSettingsLayoutInput fewer = in;
        fewer.warnings = 0;
        fewer.efforts.clear();
        const AgentSettingsLayout F = layout_agent_settings(fewer, AgentSettingsMetrics::for_text_scale(1.0f), measure);
        if (w >= 1440) {
            CHECK(L.window.y == doctest::Approx(30 + std::round((h - 60) * 0.12f)));
            CHECK(F.window.y == doctest::Approx(L.window.y));
            CHECK(F.window.h <= L.window.h);
        }
        // On this machine, with a live run: the note under the presets.
        AgentSettingsLayoutInput local = in;
        local.note = true;
        local.warnings = 0;
        const AgentSettingsLayout N = layout_agent_settings(local, AgentSettingsMetrics::for_text_scale(1.0f), measure);
        CHECK(N.window.contains(N.note));
        CHECK(N.note.y >= N.presets.back().bottom());
        CHECK(N.base_url.y >= N.note.bottom());
    }
}

TEST_CASE("agent settings: Interface Size stays above the scroll area") {
    DesktopSettings desktop;
    desktop.start(tmp_dir("desktop-layout"));
    AgentSettings s;
    AgentSettings::Options options;
    const WidgetMeasure measure = [](const std::string& text, WidgetFont) { return 8.0f * text.size(); };
    const AgentSettingsMetrics metrics = AgentSettingsMetrics::for_text_scale(1.0f);
    const auto without_zoom = layout_agent_settings(s.layout_input({0, 0, 1440, 900}), metrics, measure);
    CHECK(without_zoom.zoom_label.empty());
    CHECK(without_zoom.zoom_combo.empty());
    options.desktop_settings = &desktop;
    s.start(options);

    for (const float width : {1440.0f, 460.0f, 265.0f}) {
        CAPTURE(width);
        const auto input = s.layout_input({0, 30, width, 240});
        const auto layout = layout_agent_settings(input, metrics, measure);
        REQUIRE_FALSE(layout.presets.empty());
        CHECK(layout.content_h > layout.window.h);
        CHECK(layout.window.contains(layout.zoom_label));
        CHECK(layout.window.contains(layout.zoom_combo));
        CHECK(layout.zoom_label.w >= measure("Interface Size", WidgetFont::label));
        CHECK_FALSE(layout.zoom_label.overlaps(layout.zoom_combo));
        const bool title_row = width == 1440.0f;
        const bool compact = width == 265.0f;
        if (title_row) {
            CHECK(layout.zoom_label.y == layout.title.y);
            CHECK(layout.zoom_label.x >= layout.title.x +
                  measure(std::string(caliper_names::kProductAgentTitle), WidgetFont::label));
        } else {
            CHECK(layout.zoom_label.y >= layout.title.bottom());
        }
        CHECK(layout.zoom_combo.y == (compact ? layout.zoom_label.bottom() + metrics.gap : layout.zoom_label.y));
        for (const auto& rect : {layout.zoom_label, layout.zoom_combo, layout.zoom_out, layout.zoom_in, layout.zoom_reset}) {
            CHECK_FALSE(rect.overlaps(layout.close));
            if (!rect.empty()) CHECK(rect.bottom() < layout.presets.front().y);
        }
        CHECK(layout.zoom_out.empty() == compact);
        CHECK(layout.zoom_in.empty() == compact);
        CHECK(layout.zoom_reset.empty() == compact);
    }
}

TEST_CASE("agent settings: Interface Size selects the shared desktop zoom") {
    const fs::path dir = tmp_dir("desktop-selector");
    const auto path = dir / "settings.json";
    write_text(path, R"({"interface_size":120})");
    DesktopSettings desktop;
    desktop.start(dir);
    const auto zoom = desktop.zoom();
    AgentSettings s;
    AgentSettings::Options options;
    options.desktop_settings = &desktop;
    s.start(options);
    s.set_open(true);

    ImGuiContext* ctx = ImGui::CreateContext();
    struct ContextGuard {
        ImGuiContext* ctx;
        ~ContextGuard() { ImGui::DestroyContext(ctx); }
    } guard{ctx};
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    const WidgetRect area{0, 0, 320, 260};
    io.DisplaySize = ImVec2(area.w, area.h);
    const BlueprintLook look;
    const auto draw = [&](bool capture_text = false) {
        desktop.refresh();
        ImGui::NewFrame();
        if (capture_text) ImGui::LogToBuffer();
        s.draw(area.x, area.y, area.w, area.h, look);
        std::string text;
        if (capture_text) {
            text = ctx->LogBuffer.c_str();
            ImGui::LogFinish();
        }
        ImGui::Render();
        for (ImTextureData* texture : ImGui::GetPlatformIO().Textures) {
            if (texture->Status == ImTextureStatus_WantCreate || texture->Status == ImTextureStatus_WantUpdates) {
                texture->SetTexID(1);
                texture->SetStatus(ImTextureStatus_OK);
            }
        }
        return text;
    };
    const auto click = [&](float x, float y) {
        io.AddMousePosEvent(x, y);
        draw();
        io.AddMouseButtonEvent(0, true);
        draw();
        io.AddMouseButtonEvent(0, false);
        draw();
    };
    draw();
    const WidgetMeasure measure = [&](const std::string& text, WidgetFont font) {
        const float size = font == WidgetFont::mono ? look.mono_size : look.ui_size;
        return ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x;
    };
    const auto input = s.layout_input(area);
    const auto layout = layout_agent_settings(input, AgentSettingsMetrics::for_text_scale(look.text_scale), measure);
    const std::vector<std::string> labels{"83%", "91%", "100%", "110%", "120%"};
    REQUIRE(input.zoom_choices == labels);
    REQUIRE_FALSE(layout.zoom_combo.empty());
    const float combo_x = layout.zoom_combo.x + layout.zoom_combo.w * 0.5f;
    const float combo_y = layout.zoom_combo.y + layout.zoom_combo.h * 0.5f;
    const float row_height = look.ui_size + ImGui::GetStyle().ItemSpacing.y;
    for (int step = zoom.minimum; step <= zoom.maximum; ++step) {
        CAPTURE(step);
        const auto& percent = labels.at(step - zoom.minimum);

        click(combo_x, combo_y);
        draw();
        REQUIRE(ctx->OpenPopupStack.Size == 1);
        const ImGuiWindow* popup = ctx->OpenPopupStack.back().Window;
        REQUIRE(popup != nullptr);
        const float first_y = popup->DC.CursorStartPos.y;
        const float last_y = first_y + row_height * (zoom.maximum - zoom.minimum);
        const float text_x = popup->DC.CursorStartPos.x;
        CHECK(popup->InnerClipRect.Contains(ImVec2(text_x, first_y)));
        CHECK(popup->InnerClipRect.Contains(ImVec2(text_x + measure(percent, WidgetFont::label), last_y + look.ui_size - 1)));
        CHECK(popup->ScrollMax.y == 0.0f);

        click(popup->Pos.x + popup->Size.x * 0.5f, first_y + row_height * (step - zoom.minimum) + look.ui_size * 0.5f);
        CHECK(desktop.zoom().half_steps == step);
        CHECK(json::parse(read_text(path.string())).at("interface_size") == std::stoi(percent));
        CHECK(ctx->OpenPopupStack.empty());
        CHECK(draw(true).find(percent) != std::string::npos);
    }
    desktop.set_zoom({});
    CHECK(draw(true).find("100%") != std::string::npos);

    // The popup starts on the current step and accepts a keyboard selection.
    click(combo_x, combo_y);
    draw();
    const auto key = [&](ImGuiKey key) {
        io.AddKeyEvent(key, true);
        draw();
        io.AddKeyEvent(key, false);
        draw();
    };
    const bool next = zoom.default_steps < zoom.maximum;
    key(next ? ImGuiKey_DownArrow : ImGuiKey_UpArrow);
    key(ImGuiKey_Enter);
    CHECK(desktop.zoom().half_steps == zoom.default_steps + (next ? 1 : -1));
    CHECK(ctx->OpenPopupStack.empty());

    write_text(path, R"({"interface_size":12})");
    CHECK(draw(true).find("Fix interface_size in settings.json.") != std::string::npos);
    CHECK(desktop.zoom().percent() == 100);
    const auto error_layout = layout_agent_settings(s.layout_input(area),
        AgentSettingsMetrics::for_text_scale(look.text_scale), measure);
    CHECK(error_layout.window.contains(error_layout.zoom_note));
    CHECK(error_layout.zoom_note.y >= error_layout.zoom_combo.bottom());
    CHECK(error_layout.zoom_note.bottom() < error_layout.presets.front().y);
    CHECK(error_layout.zoom_note.w >= measure("settings.json.", WidgetFont::label));
    click(combo_x, combo_y);
    CHECK(ctx->OpenPopupStack.empty());
    CHECK(read_text(path.string()) == R"({"interface_size":12})");

    write_text(path, R"({"interface_size":83})");
    const auto repaired = draw(true);
    CHECK(repaired.find("83%") != std::string::npos);
    CHECK(repaired.find("Fix interface_size") == std::string::npos);
    CHECK(s.is_open());
}

TEST_SUITE_END();
