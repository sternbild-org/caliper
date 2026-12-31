#pragma once
// "Save changes to <name>?", the modal that each window of the person draws while the app asks it. The app window owns the
// question (app/builder/save_prompt.h), and the browser page reads it from the snapshot of the session.
// Enter saves and Esc cancels.

#include "runtime/ui/window_bars.h"
#include <core/session/page_tab.h>

#include <optional>

namespace caliper_ui {

inline constexpr char kSaveCopyLabel[] = "Save as Copy";

// Draws the question, and closes the modal of the last one when there is none. Returns the answer that the person gave in
// this frame. `items` gets the places of the buttons as "save:save", "save:cancel" and "save:dont-save".
std::optional<caliper_builder::SaveAnswer> draw_save_question(const std::optional<caliper_builder::SaveQuestion>& question,
                                                              BarItems* items = nullptr);

}  // namespace caliper_ui
