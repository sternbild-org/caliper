// The headless frame updates the font atlas and reads glyphs from the draw lists.
#include "headless_page_ui.h"

#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <cstdint>
#include <functional>
#include <string>

namespace caliper_test {

HeadlessPageUi::HeadlessPageUi() {
    ImGui::SetCurrentContext(ctx);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.DisplaySize = ImVec2(1440.0f, 900.0f);
    io.DeltaTime = 1.0f / 60.0f;
    sternbild::FontPaths paths = sternbild::default_font_paths();
    paths.display_font.clear();
    REQUIRE(sternbild::load_fonts(paths));
    sternbild::apply_style();
}

HeadlessPageUi::~HeadlessPageUi() {
    sternbild::load_fonts_from_memory(nullptr, 0, nullptr, 0);
    ImGui::DestroyContext(ctx);
    ImGui::SetCurrentContext(prev);
}

void HeadlessPageUi::key(ImGuiKey key, const std::function<void()>& draw, bool command) {
    ImGuiIO& io = ImGui::GetIO();
    const auto mod = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
    if (command) io.AddKeyEvent(mod, true);
    io.AddKeyEvent(key, true);
    draw();
    io.AddKeyEvent(key, false);
    if (command) io.AddKeyEvent(mod, false);
    draw();
}

void HeadlessPageUi::frame(const std::function<void()>& draw) {
    ImGui::NewFrame();
    draw();
    ImGui::Render();
    new_glyphs = false;
    for (ImTextureData* tex : ImGui::GetPlatformIO().Textures) {
        if (tex->Status == ImTextureStatus_WantCreate || tex->Status == ImTextureStatus_WantUpdates) {
            new_glyphs = true;
            tex->SetTexID(static_cast<ImTextureID>(static_cast<intptr_t>(1)));
            tex->SetStatus(ImTextureStatus_OK);
        } else if (tex->Status == ImTextureStatus_WantDestroy) {
            tex->SetTexID(ImTextureID_Invalid);
            tex->SetStatus(ImTextureStatus_Destroyed);
        }
    }
}

std::vector<DrawnGlyph> drawn_glyphs(const ImRect& area) {
    const auto find = [](const ImDrawVert& from, const ImDrawVert& to) -> const ImFontGlyph* {
        auto& pool = ImGui::GetIO().Fonts->Builder->BakedPool;
        for (int k = 0; k < pool.Size; ++k)
            for (const auto& glyph : pool[k].Glyphs)
                if (glyph.Visible && glyph.U0 == from.uv.x && glyph.V0 == from.uv.y && glyph.U1 == to.uv.x && glyph.V1 == to.uv.y)
                    return &glyph;
        return nullptr;
    };
    std::vector<DrawnGlyph> glyphs;
    for (const auto* list : ImGui::GetDrawData()->CmdLists)
        for (const auto& cmd : list->CmdBuffer)
            for (unsigned i = 0; i + 2 < cmd.ElemCount; i += 3) {   // a glyph has two triangles, the first with both corners
                const auto at = [&](unsigned k) { return list->VtxBuffer[cmd.VtxOffset + list->IdxBuffer[cmd.IdxOffset + k]]; };
                const ImVec2 a = at(i).pos, b = at(i + 2).pos;
                const ImRect ink(ImMin(a, b), ImMax(a, b));    // The glyphs of a vertical text have a turn.
                if (!area.Contains(a) || !ImRect(cmd.ClipRect).Contains(ink.GetCenter())) continue;
                if (const ImFontGlyph* glyph = find(at(i), at(i + 2)))
                    glyphs.push_back({static_cast<ImWchar>(glyph->Codepoint), ink});
            }
    return glyphs;
}

std::string drawn_words(const ImRect& area) {
    std::string words;
    for (const DrawnGlyph& glyph : drawn_glyphs(area)) words += static_cast<char>(glyph.letter);
    return words;
}

}  // namespace caliper_test
