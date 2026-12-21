// Supply the theme for live controls and views.
// CaliperApp owns the state. The frame thread handles errors within the app.
#include "app/application/live_look.h"
#include "runtime/live/live_controls.h"
#include "runtime/live/live_views_state.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"
#include <imgui.h>

// The live page's run bar and selection details in the house style: key
// buttons, secondary labels, the dense booktabs table, and bronze for the
// shared selection's highlight.
caliper_live::ControlsLook house_controls_look() {
    caliper_live::ControlsLook l;
    l.button = [](const char* label, bool enabled, const char* reason) {
        return sternbild::key_button("", label, enabled, reason);
    };
    l.label = [](const char* text) {
        ImGui::PushStyleColor(ImGuiCol_Text, sternbild::col::secondary);
        ImGui::TextUnformatted(text);
        ImGui::PopStyleColor();
    };
    l.begin_table = [](const char* id, int columns) { return sternbild::begin_table(id, columns); };
    l.end_table = [] { sternbild::end_table(); };
    l.header_row = [] { sternbild::table_header_row(); };
    l.text = sternbild::col::parchment;
    l.secondary = sternbild::col::secondary;
    l.faint = sternbild::col::faint;
    return l;
}

// The live views' headers in the house style: the info string in mono at the
// small size, the tools in the UI face at the small size, bronze for a
// pressed tool and the live dot.
caliper_live_views::Look house_view_look() {
    caliper_live_views::Look l;
    l.mono = sternbild::fonts().mono;
    l.mono_size = sternbild::font_size::ui_small;
    l.small_size = sternbild::font_size::ui_small;
    l.text = sternbild::col::parchment;
    l.faint = sternbild::col::faint;
    l.rule = sternbild::col::rule;
    l.accent = sternbild::col::bronze;
    l.plot = sternbild::col::parchment;
    return l;
}
