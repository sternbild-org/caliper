// Draw common start screen controls and report their rectangles on the frame thread.
// The views own input fields and decide which actions to request.
#pragma once

#include "app/pages/landing_observations.h"
#include "runtime/ui/sternbild_theme.h"

#include <imgui.h>

#include <string>

namespace landing_controls {

inline constexpr float kPlate = 24.0f;   // primary_button's documented height

// An empty table keeps its header and says so in a single body row; a
// header with no body would put the bottomrule right on the midrule.
inline constexpr ImVec2 kEmptyTableSize(0.0f, sternbild::metric::row * 2.0f + 2.0f);

int grow_string(ImGuiInputTextCallbackData* data);
bool any_popup_open();
std::string title_case_word(std::string s);
void cell_text(const char* text, ImFont* face, float size, ImU32 colour, bool right_align = false);
void cell_wrapped(const char* text, ImFont* face, float size, ImU32 colour);
void faint_line(const char* text);
float ascent(ImFont* face, float size);
void empty_row(const char* text);
bool teal_row(const char* id, bool selected, bool* double_clicked = nullptr);
// End an open table with sternbild::end_table().
bool list_table(const char* id, int columns, ImVec2 size, ImGuiTableFlags extra);
void section_heading(const char* title, const char* subtitle, float right_w = 0.0f);
void heading_done(ImVec2 at);
void clipped_text(const char* text, ImFont* face, float size, ImU32 colour, float max_w);

// Record the visible part of the last item or its entire rectangle.
void remember_item(LandingObservations& observations, const std::string& name);
void remember_rect(LandingObservations& observations, const std::string& name);

}  // namespace landing_controls
