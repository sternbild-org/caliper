// Track row and column flow for one piece on its draw thread. The backend owns field items.
#include "runtime/interface_engine/ui_imgui_flow.h"

#include <imgui.h>

#include <utility>

namespace caliper_ui {

void ImGuiFlow::begin_group(bool row) {
    thread_.check();
    ImGui::BeginGroup();
    state_.scopes.push_back({row});
}

void ImGuiFlow::end_group() {
    thread_.check();
    leave_scope();
    ImGui::EndGroup();
}

void ImGuiFlow::enter_column() {
    thread_.check();
    state_.scopes.push_back({false});
}

void ImGuiFlow::leave_scope() {
    thread_.check();
    if (!state_.scopes.empty())
        state_.scopes.pop_back();
}

void ImGuiFlow::same_line(float offset, float spacing) {
    thread_.check();
    ImGui::SameLine(offset, spacing);
    state_.same_line = true;
}

void ImGuiFlow::before_item() {
    thread_.check();
    const bool same_line = std::exchange(state_.same_line, false);
    if (state_.scopes.empty())
        return;
    auto& scope = state_.scopes.back();
    if (scope.row && scope.has_item && !same_line)
        ImGui::SameLine();
    scope.has_item = true;
}

bool ImGuiFlow::in_row() const {
    thread_.check();
    return !state_.scopes.empty() && state_.scopes.back().row;
}

bool ImGuiFlow::wraps_text(bool mono) const {
    thread_.check();
    return !mono && !state_.same_line && !in_row();
}

ImGuiFlow::State ImGuiFlow::enter_area() {
    thread_.check();
    return std::exchange(state_, State{});
}

void ImGuiFlow::leave_area(State parent) {
    thread_.check();
    state_ = std::move(parent);
}

}  // namespace caliper_ui
