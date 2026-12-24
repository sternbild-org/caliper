// The modal over the page, in the house style: Save is the primary button, Cancel an outlined one and Don't Save a word.
#include "runtime/ui/save_question.h"

#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"

#include <algorithm>
#include <string>

namespace caliper_ui {
namespace {

using caliper_builder::SaveAnswer;
using caliper_builder::SaveQuestion;

constexpr const char* kId = "##save_changes";
constexpr float kWidth = 360.0f;   // the least width, thus a short name does not make a narrow modal

// The question can end without a press in this window. ImGui keeps an open modal that no one draws, and it would block the
// page.
void close_modal(ImGuiID id) {
    const auto& open = ImGui::GetCurrentContext()->OpenPopupStack;
    for (int i = 0; i < open.Size; ++i)
        if (open[i].PopupId == id) return ImGui::ClosePopupToLevel(i, true);
}

std::optional<SaveAnswer> draw_content(const SaveQuestion& question, BarItems* items) {
    const auto line = [](const std::string& text) {
        ImGui::TextUnformatted(text.c_str());
        ImGui::Dummy(ImVec2(std::max(kWidth, ImGui::CalcTextSize(text.c_str()).x), sternbild::metric::pad));
    };
    // Dear ImGui measures a new modal in a hidden frame, before it has its size and its place.
    if (ImGui::GetCurrentWindow()->Hidden) items = nullptr;
    const auto placed = [&](const char* name, bool pressed) {
        if (items) (*items)[name] = ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        return pressed;
    };
    const auto pressed = [](ImGuiKey key) { return ImGui::IsKeyPressed(key, false); };
    std::optional<SaveAnswer> answer;
    if (question.state == SaveQuestion::State::waiting) {
        // The app cannot read the open instrument before the workspace is open. Cancel drops the action that asks.
        line("Waiting for the workspace to open");
        if (placed("save:cancel", sternbild::key_button("Esc", "Cancel")) || pressed(ImGuiKey_Escape)) answer = SaveAnswer::cancel;
        return answer;
    }
    line("Save changes to " + question.name + "?");
    if (question.state == SaveQuestion::State::naming) {
        ImGui::TextUnformatted("Enter the name in the app window.");
        return answer;
    }
    const bool asking = question.state == SaveQuestion::State::asking;
    ImGui::BeginDisabled(!asking);
    if (placed("save:save", sternbild::primary_button(question.copy ? "Save as Copy" : "Save", ImVec2(0.0f, 24.0f), "Enter")))
        answer = SaveAnswer::save;
    ImGui::SameLine(0.0f, sternbild::metric::gap);
    if (placed("save:cancel", sternbild::key_button("Esc", "Cancel"))) answer = SaveAnswer::cancel;
    ImGui::SameLine(0.0f, sternbild::metric::gap);
    if (placed("save:dont-save", sternbild::word_button("Don't Save"))) answer = SaveAnswer::dont_save;
    ImGui::EndDisabled();
    if (asking && (pressed(ImGuiKey_Enter) || pressed(ImGuiKey_KeypadEnter))) answer = SaveAnswer::save;
    if (asking && pressed(ImGuiKey_Escape)) answer = SaveAnswer::cancel;
    if (!question.error.empty()) {
        ImGui::Dummy(ImVec2(0.0f, sternbild::metric::pad * 0.5f));
        ImGui::PushStyleColor(ImGuiCol_Text, sternbild::col::faint);
        ImGui::TextUnformatted(question.error.c_str());
        ImGui::PopStyleColor();
    }
    return answer;
}

}  // namespace

std::optional<SaveAnswer> draw_save_question(const std::optional<SaveQuestion>& question, BarItems* items) {
    if (!question) {
        close_modal(ImGui::GetID(kId));
        return {};
    }
    if (!ImGui::IsPopupOpen(kId)) ImGui::OpenPopup(kId);
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.4f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, sternbild::to_vec4(sternbild::with_alpha(sternbild::col::deep, 150)));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, sternbild::to_vec4(sternbild::col::plate));
    ImGui::PushStyleColor(ImGuiCol_Border, sternbild::to_vec4(sternbild::col::rule));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(sternbild::metric::gap, sternbild::metric::gap));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    std::optional<SaveAnswer> answer;
    if (ImGui::BeginPopupModal(kId, nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize)) {
        if (sternbild::fonts().ui) ImGui::PushFont(sternbild::fonts().ui, sternbild::font_size::ui);
        answer = draw_content(*question, items);
        if (answer) ImGui::CloseCurrentPopup();
        if (sternbild::fonts().ui) ImGui::PopFont();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(3);
    return answer;
}

}  // namespace caliper_ui
