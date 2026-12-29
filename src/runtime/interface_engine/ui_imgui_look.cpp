// Take the default look from the current thread's fonts and the host theme.
#include "runtime/interface_engine/ui_imgui_look.h"

#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"

namespace caliper_ui {

UiLookColors sternbild_ui_look() {
    UiLookColors l;
    l.ui_font = sternbild::fonts().ui;
    l.mono_font = sternbild::fonts().mono;
    l.ui_size = sternbild::font_size::ui;
    l.small_size = sternbild::font_size::ui_small;
    l.mono_size = sternbild::font_size::ui_small;
    l.text_scale = 1.0f;
    l.ground = sternbild::col::ground;
    l.deep = sternbild::col::deep;
    l.plate = sternbild::col::plate;
    l.plate_hover = sternbild::col::plate_hover;
    l.rule = sternbild::col::rule;
    l.rule_faint = sternbild::col::rule_faint;
    l.text = sternbild::col::parchment;
    l.secondary = sternbild::col::secondary;
    l.faint = sternbild::col::faint;
    l.accent = sternbild::col::bronze;
    l.line = sternbild::col::parchment;
    l.flat_point = sternbild::col::flat_point;
    return l;
}

}  // namespace caliper_ui
