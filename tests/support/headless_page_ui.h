// Each test owns an ImGui context on the draw thread. The fixture checks the
// fonts and restores the previous context. It needs no renderer or app session.
#pragma once

#include <imgui.h>
#include <imgui_internal.h>

#include <functional>
#include <string>
#include <vector>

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

struct DrawnGlyph {
    ImWchar letter;
    ImRect ink;
};

// The glyphs that the last frame drew in the area, in the order of the draw lists. A glyph beyond its clip rectangle does
// not show.
std::vector<DrawnGlyph> drawn_glyphs(const ImRect& area);

// The letters of these glyphs, without spaces.
std::string drawn_words(const ImRect& area);

}  // namespace caliper_test
