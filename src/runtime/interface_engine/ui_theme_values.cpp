// Resolve the host colors and metrics and the palette for numbered series.
#include "runtime/interface_engine/ui_theme_values.h"

#include "runtime/interface_engine/ui_imgui_look.h"
#include "runtime/scene/scene_palette.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"

#include <cstddef>
#include <cstdint>

namespace caliper_ui {

UiThemeTokens theme_tokens(const UiLookColors& look) {
    UiThemeTokens tok;
    const float scale = (look.text_scale > 0.0f) ? look.text_scale : 1.0f;

    tok.ground = look.ground ? look.ground : sternbild::col::ground;
    tok.deep = look.deep ? look.deep : sternbild::col::deep;
    tok.plate = look.plate ? look.plate : sternbild::col::plate;
    tok.plate_hover = look.plate_hover ? look.plate_hover : sternbild::col::plate_hover;
    tok.rule = look.rule ? look.rule : sternbild::col::rule;
    tok.rule_faint = look.rule_faint ? look.rule_faint : sternbild::col::rule_faint;
    tok.text = look.text ? look.text : sternbild::col::parchment;
    tok.secondary = look.secondary ? look.secondary : sternbild::col::secondary;
    tok.faint = look.faint ? look.faint : sternbild::col::faint;
    tok.accent = look.accent ? look.accent : sternbild::col::bronze;
    tok.focus = sternbild::col::focus;
    tok.line = look.line ? look.line : sternbild::col::parchment;
    tok.flat_point = look.flat_point ? look.flat_point : sternbild::col::flat_point;
    tok.warning = sternbild::col::warning;
    tok.status_error = sternbild::col::status_error;
    tok.error_text = sternbild::col::error_text;
    tok.status_run = sternbild::col::status_run;
    tok.status_wait = sternbild::col::status_wait;

    tok.ui_size = look.ui_size > 0.0f ? look.ui_size : sternbild::font_size::ui;
    tok.small_size = look.small_size > 0.0f ? look.small_size : sternbild::font_size::ui_small;
    tok.mono_size = look.mono_size > 0.0f ? look.mono_size : sternbild::font_size::mono;
    tok.text_scale = scale;
    tok.row_height = sternbild::metric::row * scale;
    tok.pad = sternbild::metric::pad * scale;
    tok.gap = sternbild::metric::gap * scale;
    tok.space_1 = sternbild::tokens::space::s1 * scale;
    tok.space_2 = sternbild::tokens::space::s2 * scale;
    tok.space_3 = sternbild::tokens::space::s3 * scale;
    tok.rule_width = sternbild::tokens::rule::width;
    return tok;
}

std::uint32_t theme_series_color(std::size_t index_1based) {
    static constexpr std::uint32_t kHouse[5] = {
        sternbild::col::vehicle,
        sternbild::col::dog,
        sternbild::col::bird,
        sternbild::col::cat,
        sternbild::col::other,
    };
    static constexpr std::uint32_t kPalette[16] = CALIPER_SCENE_PALETTE_INIT;
    const std::size_t idx = index_1based > 0 ? (index_1based - 1) : 0;
    return idx < 5 ? kHouse[idx] : kPalette[(idx - 5) % 16];
}

}  // namespace caliper_ui
