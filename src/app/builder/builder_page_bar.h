// The page bar draws the controls and reports each action to the pane on the frame thread.
#pragma once

#include "core/error.h"
#include "runtime/ui/window_bars.h"

#include <functional>
#include <optional>
#include <string>

namespace caliper_host {

class BuilderItems;

namespace builder_page_bar {

struct Input {
    bool build;
    bool locked;
    bool open;
    bool text;
    bool undo;
    bool redo;
};

float compact_width();
void draw(const Input& input, float max_width, bool in_popup, BuilderItems& places,
          const std::function<void(const std::string&)>& action);
std::optional<caliper_ui::StatusItem> status(bool build, const caliper_builder::Error& error);

}  // namespace builder_page_bar

}  // namespace caliper_host
