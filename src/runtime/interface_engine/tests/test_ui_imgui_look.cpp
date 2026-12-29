// Check the inputs that a piece receives from the current host.
#include "runtime/interface_engine/ui_imgui_look.h"

#include "runtime/interface_engine/ui_theme_values.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"

#include <doctest/doctest.h>

TEST_CASE("the piece inherits fonts and unscaled layout metrics from Caliper App") {
    const auto look = caliper_ui::sternbild_ui_look();
    CHECK(look.ui_font == sternbild::fonts().ui);
    CHECK(look.mono_font == sternbild::fonts().mono);
    const auto values = caliper_ui::theme_tokens(look);
    CHECK(values.ui_size == sternbild::font_size::ui);
    CHECK(values.small_size == sternbild::font_size::ui_small);
    CHECK(values.mono_size == sternbild::font_size::ui_small);
    CHECK(values.row_height == sternbild::metric::row);
}
