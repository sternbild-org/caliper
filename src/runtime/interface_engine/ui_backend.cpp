// A host without a theme override uses the built-in tables.
#include "runtime/interface_engine/ui_backend.h"

#include "runtime/interface_engine/ui_colormap.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace caliper_ui {

std::uint32_t UiBackend::theme_series_color(std::size_t index_1based) const {
    return evaluate_ui_series_color(index_1based);
}

bool UiBackend::theme_colormap(std::string_view name, double t, std::uint32_t* out_rgba) const {
    return evaluate_ui_colormap(name, t, out_rgba);
}

}  // namespace caliper_ui
