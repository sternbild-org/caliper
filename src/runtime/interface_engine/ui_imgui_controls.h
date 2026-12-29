// Draw value controls on the thread that draws the piece and return the user's edits.
// The backend owns layout and item records. ImGui owns the tab selection when the caller omits it.
// These functions keep no state. A strip with no items returns index one and no bounds.
#pragma once

#include <imgui.h>
#include <imgui_internal.h>

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace caliper_ui {

struct UiInputTextOptions;
struct UiLookColors;

namespace controls {

struct StripResult {
    int active;
    bool changed;
    std::optional<ImRect> bounds;
};

bool has_custom_accent(ImU32 accent);
StripResult tabs(const UiLookColors& look, const std::string& id, const std::vector<std::string>& items,
                 std::optional<int> current, bool in_row);
StripResult segmented(const UiLookColors& look, const std::string& label,
                      const std::vector<std::string>& items, int current);
bool button(const std::string& panel, const std::string& label, float width, float height);
bool small_button(const std::string& panel, const std::string& label);
std::pair<bool, bool> checkbox(const std::string& panel, const std::string& label, bool value);
std::pair<bool, bool> toggle(const std::string& panel, const std::string& label, bool value,
                             const UiLookColors& look);
std::pair<std::string, bool> input_text(const std::string& panel, const std::string& label,
                                        std::string_view value, const UiInputTextOptions& opts);
std::pair<int, bool> combo(const std::string& panel, const std::string& label,
                           int current, const std::vector<std::string>& items);
bool selectable(const std::string& panel, const std::string& label, bool selected, bool in_table);
void progress_bar(float fraction, float width, const char* overlay);

}  // namespace controls
}  // namespace caliper_ui
