// Draw sliders and ranges on the piece thread. The field row owns track input.
// The caller owns pending edits. A reversed pair of bounds uses numerical order.
#pragma once

#include <string_view>
#include <tuple>
#include <utility>

namespace caliper_ui {

class ImGuiFieldRow;
class ImGuiUiBackend;
struct UiLookColors;
class UiSliderEdits;
struct UiSliderOptions;

namespace sliders {

// The width that a slider or a range needs in its line. A labeled one fills the line and needs little.
float width(std::string_view label);
std::pair<double, bool> draw(ImGuiUiBackend& ui, ImGuiFieldRow& fields, UiSliderEdits* edits,
                          const UiLookColors& look, std::string_view label, double value,
                          double min_v, double max_v, const UiSliderOptions& opts);
std::pair<int, bool> draw(ImGuiUiBackend& ui, ImGuiFieldRow& fields, UiSliderEdits* edits,
                          const UiLookColors& look, std::string_view label, int value,
                          int min_v, int max_v, const UiSliderOptions& opts);
std::tuple<double, double, bool> range(
    ImGuiUiBackend& ui, ImGuiFieldRow& fields, const UiLookColors& look, std::string_view label,
    double lo, double hi, double min_v, double max_v, const UiSliderOptions& opts);

}  // namespace sliders
}  // namespace caliper_ui
