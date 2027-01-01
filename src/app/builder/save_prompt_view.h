// The save prompt view draws the question when the app has no name dialog.
// SavePrompt owns the prompt state. On the frame thread, the view takes
// the question by value and returns any answer to SavePrompt.
#pragma once

#include <core/session/page_tab.h>

#include <optional>

namespace caliper_host {

std::optional<caliper_builder::SaveAnswer> draw_save_prompt(std::optional<caliper_builder::SaveQuestion> shown);

}  // namespace caliper_host
