// Draw the status of one panel on the frame thread.
// The panel owns its output and widgets. The view borrows its inputs for the call.
#pragma once

#include "core/load_stage.h"
#include "core/source_gate.h"
#include "runtime/interface_engine/ui_frame.h"
#include "runtime/interface_engine/ui_imgui_look.h"
#include "runtime/loading/load_progress.h"

#include <imgui.h>

#include <cstdint>
#include <optional>
#include <string_view>

namespace caliper_ui {

void draw_load_surface(ImVec2 rect_min, ImVec2 rect_max,
                       const caliper_host::LoadSurface& surface, const UiLookColors& look);

void draw_ui_loading_state(ImVec2 rect_min, ImVec2 rect_max,
                           const caliper::SourceGate& gate, const UiLookColors& look,
                           const caliper::LoadStage* work = nullptr, bool held = false);

// Marks a retained complete frame that belongs to another step than the one requested:
// a plate in the panel's bottom right corner names the frame's step and the current stage.
// Panels with a title strip show the same mark there instead (blueprint_runtime.cpp).
void draw_ui_held_mark(ImVec2 rect_min, ImVec2 rect_max, std::int64_t shown_step,
                       const caliper::LoadStage& stage, const UiLookColors& look, ImDrawList* dl = nullptr);

// An absent stage leaves the current panel status unchanged.
std::optional<caliper::LoadStage> ui_other_step_stage(std::optional<std::int64_t> shown_step,
                                                      const UiFrameInput& input, const caliper::SourceGate& gate,
                                                      std::optional<std::int64_t> drawn_step);

void draw_ui_recompute_bar(ImVec2 rect_min, ImVec2 rect_max,
                           const caliper::LoadStage& stage, const UiLookColors& look,
                           ImDrawList* dl = nullptr);

void draw_ui_error_card(
    ImVec2 rect_min,
    ImVec2 rect_max,
    const UiDiagnostic& diag,
    const UiLookColors& look,
    std::string_view heading = "UI piece error");

void draw_ui_slow_frame_mark(
    ImVec2 rect_min,
    ImVec2 rect_max,
    double frame_ms,
    const UiLookColors& look,
    ImDrawList* draw_list = nullptr);

}  // namespace caliper_ui
