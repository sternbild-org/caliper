#pragma once
// A headless ImGui context for the start screen's tests (pages/landing_screen.h):
// the house fonts and style, no renderer (textures are marked created at the
// end of each frame), named controls and ImGui input events.
#include "runtime/ui/control_press.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <functional>
#include <string>

struct HeadlessLandingUi {
    ImGuiContext* ctx = nullptr;
    static constexpr float kWidth = 1440.0f;
    static constexpr float kHeight = 900.0f;

    HeadlessLandingUi() {
        ctx = ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DisplaySize = ImVec2(kWidth, kHeight);
        io.DeltaTime = 1.0f / 60.0f;
        sternbild::FontPaths fonts = sternbild::default_font_paths();
        fonts.display_font.clear();
        sternbild::load_fonts(fonts);
        sternbild::apply_style();
    }

    ~HeadlessLandingUi() {
        // The faces belong to the atlas of this context. A later case on this thread must not find them.
        sternbild::release_fonts();
        ImGui::DestroyContext(ctx);
    }

    void frame(const std::function<void()>& draw_fn) {
        ImGui::NewFrame();
        draw_fn();
        ImGui::Render();
        for (ImTextureData* tex : ImGui::GetPlatformIO().Textures) {
            if (tex->Status == ImTextureStatus_WantCreate ||
                tex->Status == ImTextureStatus_WantUpdates) {
                tex->SetTexID(static_cast<ImTextureID>(1));
                tex->SetStatus(ImTextureStatus_OK);
            } else if (tex->Status == ImTextureStatus_WantDestroy) {
                tex->SetTexID(ImTextureID_Invalid);
                tex->SetStatus(ImTextureStatus_Destroyed);
            }
        }
    }

    // The draw offers the controls. Keep one request until the driver reports
    // acceptance or refusal, including when a popup opens or an edit ends.
    caliper_ui::ControlPress::Answer request(const std::string& name, const std::function<void()>& draw_fn) {
        caliper_ui::ControlPress control;
        for (;;) {
            control.offer(name);
            frame(draw_fn);
            auto answer = control.answer("landing", {});
            if (answer.pressed || !answer.error.empty()) return answer;
        }
    }

    void press(const std::string& name, const std::function<void()>& draw_fn) {
        const auto answer = request(name, draw_fn);
        REQUIRE_MESSAGE(answer.pressed, answer.error);
    }

    void require_disabled(const std::string& name, const std::function<void()>& draw_fn) {
        const auto answer = request(name, draw_fn);
        REQUIRE_FALSE(answer.pressed);
        // ControlPress also refuses absent and hidden controls.
        REQUIRE_MESSAGE(answer.error.find("is disabled") != std::string::npos, answer.error);
    }

    void enter(const std::function<void()>& draw_fn) {
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
        frame(draw_fn);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
        frame(draw_fn);
    }

    void click_center(const float rect[4], const std::function<void()>& draw_fn) {
        ImGuiIO& io = ImGui::GetIO();
        const float cx = rect[0] + rect[2] * 0.5f;
        const float cy = rect[1] + rect[3] * 0.5f;
        io.AddMousePosEvent(cx, cy);
        frame(draw_fn);
        io.AddMouseButtonEvent(0, true);
        frame(draw_fn);
        io.AddMouseButtonEvent(0, false);
        frame(draw_fn);
    }

    void right_click_center(const float rect[4], const std::function<void()>& draw_fn) {
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(rect[0] + rect[2] * 0.5f, rect[1] + rect[3] * 0.5f);
        frame(draw_fn);
        io.AddMouseButtonEvent(1, true);
        frame(draw_fn);
        io.AddMouseButtonEvent(1, false);
        frame(draw_fn);
    }

    // Characters for the field that has the keyboard, then a frame.
    void type(const char* text, const std::function<void()>& draw_fn) {
        ImGui::GetIO().AddInputCharactersUTF8(text);
        frame(draw_fn);
    }

    void double_click_center(const float rect[4], const std::function<void()>& draw_fn) {
        ImGuiIO& io = ImGui::GetIO();
        const float cx = rect[0] + rect[2] * 0.5f;
        const float cy = rect[1] + rect[3] * 0.5f;
        io.AddMousePosEvent(cx, cy);
        frame(draw_fn);
        io.AddMouseButtonEvent(0, true);
        frame(draw_fn);
        io.AddMouseButtonEvent(0, false);
        frame(draw_fn);
        io.AddMouseButtonEvent(0, true);
        frame(draw_fn);
        io.AddMouseButtonEvent(0, false);
        frame(draw_fn);
    }
};
