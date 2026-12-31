// Track row and column flow for one piece on its draw thread. The backend owns field items.
#include "runtime/interface_engine/ui_imgui_flow.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <cstddef>
#include <utility>

namespace caliper_ui {

namespace {

// Near 4,000 pixels, adjacent float values differ by 1/4096 pixel.
// A quarter pixel is too small to see but far exceeds the roundoff in the sum of hundreds of item widths.
constexpr float kRounding = 0.25f;

// The space from the cursor to the visible edge of the panel or of the table column. A clipped parent does not change it,
// thus the lines do not follow a scroll.
float room() {
    const auto* table = ImGui::GetCurrentContext()->CurrentTable;
    const auto* window = ImGui::GetCurrentWindow();
    const float edge = table && table->CurrentColumn >= 0 ? table->Columns[table->CurrentColumn].MaxX : window->InnerRect.Max.x;
    return edge - window->DC.CursorPos.x;
}

bool stands_at(ImVec2 place) {
    const ImVec2 cursor = ImGui::GetCurrentWindow()->DC.CursorPos;
    return cursor.x == place.x && cursor.y == place.y;
}

}  // namespace

ImGuiFlow::State::Beside ImGuiFlow::step_beside(float offset, float spacing) {
    const auto& dc = ImGui::GetCurrentWindow()->DC;
    const ImVec2 next_line = dc.CursorPos, content_max = dc.CursorMaxPos;
    ImGui::SameLine(offset, spacing);
    return {dc.CursorPos, next_line, content_max};
}

// Take back the step beside the item before. Nothing was drawn there.
void ImGuiFlow::start_line(const State::Beside& beside) {
    auto& dc = ImGui::GetCurrentWindow()->DC;
    dc.CursorPos = beside.next_line;
    dc.CursorMaxPos = beside.content_max;
    dc.CurrLineSize = ImVec2(0.0f, 0.0f);
    dc.CurrLineTextBaseOffset = 0.0f;
    dc.IsSameLine = false;
}

bool ImGuiFlow::leads() const {
    return !state_.scopes.empty() && !state_.scopes.back().has_item;
}

// Go to the place of the next item. An item that starts its line has no item beside it.
std::optional<ImGuiFlow::State::Beside> ImGuiFlow::place_item() {
    auto beside = std::exchange(state_.beside, std::nullopt);
    if (state_.scopes.empty())
        return beside;
    auto& scope = state_.scopes.back();
    if (scope.row && scope.has_item && !beside)
        beside = step_beside(0.0f, -1.0f);
    scope.has_item = true;
    return beside;
}

// The next item leads one or more blocks that hold no drawing yet. Start them again on the next line.
void ImGuiFlow::move_block() {
    auto& scopes = state_.scopes;
    std::size_t first = scopes.size() - 1;
    while (scopes[first].group && !scopes[first].beside && scopes[first].leads)
        --first;
    if (!scopes[first].group || !scopes[first].beside || !stands_at(scopes[first].beside->at))
        return;
    for (std::size_t i = first; i < scopes.size(); ++i) {
        ImGui::GetCurrentContext()->GroupStack.back().EmitItem = false;
        ImGui::EndGroup();
    }
    start_line(*scopes[first].beside);
    scopes[first].beside.reset();
    for (std::size_t i = first; i < scopes.size(); ++i)
        ImGui::BeginGroup();
}

void ImGuiFlow::begin_group(bool row) {
    thread_.check();
    const bool first = leads();
    const auto beside = place_item();
    ImGui::BeginGroup();
    state_.scopes.push_back({row, false, true, first, beside});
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
    const auto pending = state_.beside;
    const bool again = pending && stands_at(pending->at);
    state_.beside = step_beside(offset, spacing);
    if (again)    // A second call with no item between them moves the place in the same line.
        state_.beside->next_line = pending->next_line;
}

void ImGuiFlow::before_item(float width) {
    thread_.check();
    const bool first = leads();
    const auto beside = place_item();
    if (width <= 0.0f || ImGui::GetCurrentWindow()->SkipItems || width <= room() + kRounding)
        return;
    if (!beside) {
        if (first) move_block();
    } else if (stands_at(beside->at)) {
        start_line(*beside);
    }
}

bool ImGuiFlow::in_row() const {
    thread_.check();
    return !state_.scopes.empty() && state_.scopes.back().row;
}

bool ImGuiFlow::wraps_text(bool mono) const {
    thread_.check();
    return !mono && !state_.beside && !in_row();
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
