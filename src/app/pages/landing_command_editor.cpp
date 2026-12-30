#include "app/pages/landing_command_editor.h"

#include "runtime/ui/control_press.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <cstddef>

LandingCommandEditor::Input LandingCommandEditor::draw(const char* hint, float field_width) {
    const ImGuiID command_id = ImGui::GetID("##command");
    command_id_ = command_id;
    const bool was_active = ImGui::GetActiveID() == command_id;
    const bool esc = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (focus_command_) {
        ImGui::SetKeyboardFocusHere();
        focus_command_ = false;
    }
    ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32_BLACK_TRANS);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, IM_COL32_BLACK_TRANS);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32_BLACK_TRANS);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                        ImVec2(0.0f, ImGui::GetStyle().FramePadding.y));
    ImGui::SetNextItemWidth(field_width);
    // One focus mark only: the teal rule under the line, not ImGui's nav
    // rectangle that ⌘K's keyboard focus would draw around it.
    ImGui::PushStyleColor(ImGuiCol_NavCursor, IM_COL32_BLACK_TRANS);
    auto resize = [](ImGuiInputTextCallbackData* data) {
        if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
            auto& text = static_cast<LandingCommandEditor*>(data->UserData)->command_;
            text.resize(static_cast<size_t>(data->BufTextLen));
            data->Buf = text.data();
        }
        return 0;
    };
    const bool entered = caliper_ui::ControlPress::item("command:search", "##command", [&](auto id) {
        return ImGui::InputTextWithHint(id, hint, command_.data(), command_.capacity() + 1,
                                        ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackResize,
                                        resize, this);
    });
    command_active_ = ImGui::IsItemActive();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(4);
    return {entered, esc, was_active};
}

void LandingCommandEditor::clear() {
    command_.clear();
}

void LandingCommandEditor::cancel() {
    clear();
    command_active_ = false;
}

void LandingCommandEditor::clear_after_open() {
    clear();
    if (ImGuiInputTextState* line = ImGui::GetInputTextState(command_id_)) line->ReloadUserBufAndMoveToEnd();
}
