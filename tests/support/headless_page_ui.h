// Each test owns an ImGui context on the draw thread. The fixture checks the
// fonts and restores the previous context. It needs no renderer or app session.
#pragma once

#include <imgui.h>
#include <imgui_internal.h>

#include <functional>
#include <string>

namespace caliper_test {

struct HeadlessPageUi {
    HeadlessPageUi();
    ~HeadlessPageUi();

    void key(ImGuiKey key, const std::function<void()>& draw, bool command = false);
    void frame(const std::function<void()>& draw);

    ImGuiContext* prev = ImGui::GetCurrentContext();
    ImGuiContext* ctx = ImGui::CreateContext();
    bool new_glyphs = false;   // the last frame drew a text for the first time, and the glyph atlas grew
};

// The letters that the last frame drew in the area, without spaces.
std::string drawn_words(const ImRect& area);

}  // namespace caliper_test
