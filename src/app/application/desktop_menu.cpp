// Determine which desktop menu actions are available.
// CaliperApp owns the state. The frame thread handles errors within the app.
#include "app/application/application.h"
#if defined(__APPLE__)
#include "app/platform/desktop_menu.h"
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_internal.h>
#endif
#if defined(__APPLE__) && CALIPER_WITH_BUILDER
#include "app/builder/builder_pane.h"
#endif

#ifdef __APPLE__
bool CaliperApp::desktop_menu_enabled(caliper_host::DesktopMenu::Action action) {
    using Action = caliper_host::DesktopMenu::Action;
    if (glfwWindowShouldClose(window_)) return false;
    const auto zoom = desktop_settings_.zoom();
    if (action == Action::zoom_in) return zoom.half_steps < zoom.maximum;
    if (action == Action::zoom_out) return zoom.half_steps > zoom.minimum;
    if (action == Action::zoom_reset) return zoom.half_steps != zoom.default_steps;
    if (save_prompt_.waiting()) return false;

    const bool home = page_ == AppPage::Landing;
    const auto* text = ImGui::GetInputTextState(ImGui::GetActiveID());
    const bool history = action == Action::undo || action == Action::redo;
    if (popup_open_prev_) {
        if (!history || !text) return false;
        // Only the frontmost modal's active field can receive a menu chord.
        const ImGuiContext& ui = *ImGui::GetCurrentContext();
        ImGuiWindow* modal = ImGui::GetTopMostPopupModal();
        if (!modal || ui.OpenPopupStack.back().Window != modal || !ui.ActiveIdWindow ||
            !ImGui::IsWindowChildOf(ui.ActiveIdWindow, modal, false, false))
            return false;
    }
    if (action == Action::close) return true;
    if (history && text)
        return !(text->Flags & (ImGuiInputTextFlags_ReadOnly | ImGuiInputTextFlags_NoUndoRedo));

#if CALIPER_WITH_BUILDER
    if (save_prompt_.instruments.active()) return false;
    if (action == Action::settings)
        return agent_settings_.is_open() || !agent_settings_open();
    if (agent_settings_open()) return false;
    if (page_ == AppPage::Blueprint) {
        if (action == Action::command) return true;
        if (action == Action::find) {
            const auto widget = blueprint_page_->widget_state();
            return widget == "idle" || widget == "applied";
        }
        if (action == Action::save) {
            auto* builder = blueprint_page_->builder();
            const auto widget = blueprint_page_->widget_state();
            return builder && builder->build_mode() && builder->open_blueprint() &&
                (widget == "idle" || widget == "applied");
        }
        if (ImGui::GetIO().WantTextInput) return false;
        const int entry = blueprint_entry_.empty() ? -1 : loader_->find(blueprint_entry_);
        if (entry >= 0 && workspace_instrument_id(loader_->at(entry)).empty()) return false;
        if (action == Action::new_instrument) return true;
        if (history) {
            auto* builder = blueprint_page_->builder();
            const auto widget = blueprint_page_->widget_state();
            return builder && builder->open_blueprint() && (widget == "idle" || widget == "applied") &&
                (action == Action::undo ? builder->can_undo() : builder->can_redo());
        }
    }
#endif
    return home && (action == Action::open_project || action == Action::attach_session ||
                    action == Action::find || action == Action::command || (action == Action::live_page && live_.attached()));
}
#endif
