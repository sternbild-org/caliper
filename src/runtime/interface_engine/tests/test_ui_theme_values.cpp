// Check the values a piece receives for scaled metrics and numbered series.
#include "runtime/interface_engine/ui_theme_values.h"

#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/ui/sternbild_theme.h"

#include <doctest/doctest.h>

namespace caliper_ui {

TEST_CASE("the host scale applies to theme spacing and leaves explicit colors intact") {
    UiLookColors look;
    look.text_scale = 2;
    look.accent = sternbild::col::focus;
    const auto tokens = theme_tokens(look);
    CHECK(tokens.gap == 2 * sternbild::metric::gap);
    CHECK(tokens.row_height == 2 * sternbild::metric::row);
    CHECK(tokens.accent == look.accent);
    CHECK(tokens.ground == sternbild::col::ground);
}

TEST_CASE("the host and the piece agree through the first repeated series color") {
    // Five theme colors precede the sixteen entries of the scene palette.
    for (std::size_t index = 0; index <= 5 + 16 + 1; ++index)
        CHECK(theme_series_color(index) == evaluate_ui_series_color(index));
}

}  // namespace caliper_ui
