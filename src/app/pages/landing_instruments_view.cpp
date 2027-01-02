// The table and inspector share the same saved row and availability checks.
#include "app/pages/landing_instruments_view.h"

#include "runtime/instrument_host/instrument_loader.h"
#include "runtime/instrument_host/instrument_manifest.h"
#include "app/pages/landing_controls.h"
#include "runtime/ui/control_press.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"
#include "runtime/ui/window_bars.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace landing_controls;
namespace col = sternbild::col;
namespace font_size = sternbild::font_size;
namespace metric = sternbild::metric;
namespace tokens = sternbild::tokens;

using caliper_host::InstrumentEntry;
using caliper_host::InstrumentKind;
using caliper_host::InstrumentLoader;
using caliper_host::InstrumentStatus;

const char* status_word(InstrumentStatus s) {
    switch (s) {
        case InstrumentStatus::Ready:       return "READY";
        case InstrumentStatus::Active:      return "ACTIVE";
        case InstrumentStatus::Closing:     return "CLOSING";
        case InstrumentStatus::Refused:     return "REFUSED";
        case InstrumentStatus::Failed:      return "FAILED";
        case InstrumentStatus::Quarantined: return "QUARANTINED";
        case InstrumentStatus::Shadowed:    return "SHADOWED";
    }
    return "UNKNOWN";
}

// Pre-attentive colour: the running instrument is the one teal status, as
// state is teal on the start screen; launchable is secondary; anything that
// cannot launch recedes to faint. No red, no green (SPEC §9).
ImU32 status_colour(InstrumentStatus s) {
    switch (s) {
        case InstrumentStatus::Ready:  return col::secondary;
        case InstrumentStatus::Active: return col::live_mark;
        default:                       return col::faint;
    }
}

const LandingScreen::SavedRow* saved_row(const LandingScreen::Context& ctx, int index) {
    if (!ctx.saved) return nullptr;
    const auto it = ctx.saved->find(ctx.loader->saved_id(ctx.loader->at(index)));
    return it == ctx.saved->end() ? nullptr : &it->second;
}

const std::string& row_id(const InstrumentEntry& entry, const LandingScreen::SavedRow* saved) {
    return saved ? saved->id : entry.manifest.id;
}

}  // namespace

bool LandingInstrumentsView::saved_unavailable(const InstrumentEntry& entry) const {
    return (ctx.saved_loading || !ctx.saved_error.empty()) && !ctx.loader->saved_id(entry).empty();
}

void LandingInstrumentsView::rebuild_rows() const {
    instruments.rebuild(*ctx.loader, command, [&](int index) -> const std::string& {
        return row_id(ctx.loader->at(index), saved_row(ctx, index));
    });
}

// Instruments: the overview (Shneiderman). Dense table (Bloomberg, W&B run
// tables): tabular mono figures for ids and versions, a sortable header, row
// hover, the selected row in teal, full-row hit targets (Fitts), ↑↓ to move
// and Enter or a double click to launch.
void LandingInstrumentsView::draw_instruments() const {
    const InstrumentLoader* loader = ctx.loader;
    // The installed instruments: every entry but the open project's own, which
    // its workspace shows.
    const int installed = (loader ? loader->count() : 0) - instruments.project_count();
    {
        int unavailable = 0;
        for (int i = 0; loader && i < loader->count(); ++i)
            unavailable += !LandingInstrumentModel::project_instrument(*loader, i) && !LandingInstrumentModel::launchable(loader->at(i)) &&
                           loader->at(i).status != InstrumentStatus::Active;
        char subtitle[64];
        if (unavailable > 0)
            std::snprintf(subtitle, sizeof subtitle,
                          "%d installed \xc2\xb7 %d unavailable", installed, unavailable);
        else
            std::snprintf(subtitle, sizeof subtitle, "%d installed", installed);
        section_heading("Instruments", subtitle);
    }
    ImFont* ui = sternbild::fonts().ui;
    ImFont* mono = sternbild::fonts().mono;

    if (!loader || installed <= 0) {
        faint_line("No instruments found. Drop a dylib + <name>.caliper.toml "
                   "into the instruments folder.");
        return;
    }
    const std::vector<int>& shown = instruments.rows();

    // An empty result keeps the header (the columns stay legible) and says
    // so in the body, instead of a blank list.
    const ImVec2 size = shown.empty() ? kEmptyTableSize : ImVec2(0.0f, 0.0f);
    // Columns sit tight on their content, terminal style; the last column
    // takes the slack so the eye never crosses a gap to reach the next value.
    // ID auto-fits; VERSION leaves room for the sort chevron. No saved
    // settings: only the sort column was persisted, which reordered the
    // columns after a restart; the column order and the tag sort are fixed.
    if (list_table("##instruments", 5, size,
                               ImGuiTableFlags_Sortable |
                                   ImGuiTableFlags_SizingFixedFit |
                                   ImGuiTableFlags_NoSavedSettings)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Name",
                                ImGuiTableColumnFlags_WidthFixed |
                                    ImGuiTableColumnFlags_NoHide,
                                150.0f, LandingInstrumentModel::kName);
        ImGui::TableSetupColumn("Id", ImGuiTableColumnFlags_WidthFixed, 0.0f, LandingInstrumentModel::kId);
        // '>' marks a numeric column: the theme right-aligns its head over
        // the right-aligned figures and does not draw the marker.
        ImGui::TableSetupColumn(">Version", ImGuiTableColumnFlags_WidthFixed, 64.0f,
                                LandingInstrumentModel::kVersion);
        ImGui::TableSetupColumn("Tag",
                                ImGuiTableColumnFlags_WidthFixed |
                                    ImGuiTableColumnFlags_DefaultSort,
                                80.0f, LandingInstrumentModel::kTag);
        ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthStretch, 1.0f,
                                LandingInstrumentModel::kStatus);

        // A header that looks sortable sorts: clicking a column re-sorts the
        // rows (tag, then name, break ties) for the session.
        if (ImGuiTableSortSpecs* specs = ImGui::TableGetSortSpecs()) {
            if (specs->SpecsCount > 0) {
                const ImGuiTableColumnSortSpecs& s = specs->Specs[0];
                const int column = (int)s.ColumnUserID;
                const bool descending =
                    s.SortDirection == ImGuiSortDirection_Descending;
                if (instruments.set_sort(column, descending)) rebuild_rows();
            }
            specs->SpecsDirty = false;
        }
        sternbild::table_header_row(/*top_rule=*/false);   // the heading's rule stands in for it

        for (const int idx : shown) {
            const InstrumentEntry& e = loader->at(idx);
            const auto* saved = saved_row(ctx, idx);
            const bool selected = idx == instruments.selected();
            ImGui::PushID(idx);
            ImGui::TableNextRow(ImGuiTableRowFlags_None, metric::row);

            ImGui::TableNextColumn();
            const float cell_x = ImGui::GetCursorPosX();
            bool double_clicked = false;
            if (teal_row("##row", selected, &double_clicked) ||
                (saved && caliper_ui::pressed("instrument:" + saved->id, false))) instruments.select(idx);
            if (saved) remember_item(observations, "instrument:" + saved->id);
            if (double_clicked && LandingInstrumentModel::launchable(e)) instruments.request_launch(idx);

            // Keep a keyboard-moved selection in view. The cell clip rect of an
            // unfrozen row starts below the frozen header, so a row hidden
            // under the header counts as out of view too; centring it avoids
            // landing it right back under the header.
            if (selected && navigation.scroll_requested()) {
                const ImVec2 clip_min = ImGui::GetWindowDrawList()->GetClipRectMin();
                const ImVec2 clip_max = ImGui::GetWindowDrawList()->GetClipRectMax();
                if (ImGui::GetItemRectMin().y < clip_min.y ||
                    ImGui::GetItemRectMax().y > clip_max.y)
                    ImGui::SetScrollHereY(0.5f);
            }

            // The row hit target spans the row; the cell text starts at the
            // cell's own left edge, aligned with its header.
            ImGui::SameLine();
            ImGui::SetCursorPosX(cell_x);
            cell_text(e.manifest.name.c_str(), ui, font_size::ui, col::parchment);
            ImGui::TableNextColumn();
            cell_text(row_id(e, saved).c_str(), mono, font_size::mono, col::secondary);
            ImGui::TableNextColumn();
            cell_text(e.manifest.version.c_str(), mono, font_size::mono, col::parchment, true);
            ImGui::TableNextColumn();
            cell_text(e.manifest.tag.c_str(), ui, font_size::ui, col::secondary);
            ImGui::TableNextColumn();
            draw_row_status(e, saved, selected);
            ImGui::PopID();
        }
        if (shown.empty())
            empty_row(("No instruments match \"" + command + "\".").c_str());
        sternbild::end_table();
    }
    navigation.clear_scroll();
}

void LandingInstrumentsView::draw_row_status(const InstrumentEntry& entry, const SavedRow* saved, bool selected) const {
    if (saved_unavailable(entry)) {
        if (ctx.saved_loading) {
            // The label crosses the fill. Blend the live mark over an opaque track.
            const ImU32 fill = ImAlphaBlendColors(col::deep, sternbild::with_alpha(col::live_mark, 153));
            ImGui::PushStyleColor(ImGuiCol_FrameBg, col::deep);
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, fill);
            ImGui::ProgressBar(-static_cast<float>(ImGui::GetTime()), ImVec2(-1, ImGui::GetTextLineHeight()), "Loading");
            ImGui::PopStyleColor(2);
        } else
            ImGui::TextUnformatted(ctx.saved_error.c_str());
        observations.set_row_status(ctx.loader->saved_id(entry), ctx.saved_loading ? "Loading" : ctx.saved_error);
        return;
    }
    std::string status = status_word(entry.status);
    if (saved) caliper_ui::append_instrument_marks(status, saved->original, saved->dirty);
    const ImU32 live = selected ? col::parchment : col::live_mark;
    cell_text(status.c_str(), sternbild::fonts().ui, font_size::ui,
              entry.status == InstrumentStatus::Active ? live : col::secondary);
    if (saved) observations.set_row_status(saved->id, std::move(status));
}

void LandingInstrumentsView::draw_file_actions(const SavedRow& row) const {
    ImGui::SameLine(0.0f, metric::gap);
    if (caliper_ui::pressed("instrument-actions", sternbild::word_button("Actions"))) ImGui::OpenPopup("##instrument_actions");
    remember_item(observations, "instrument-actions");
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, sternbild::menu_padding());
    const bool menu_open = ImGui::BeginPopup("##instrument_actions");
    ImGui::PopStyleVar();
    if (menu_open) {
        auto item = [&](const char* label, const char* name, FileAction action) {
            if (caliper_ui::ControlPress::item(name, label,
                    [&](auto id) { return ImGui::MenuItem(id); })) ctx.file_action(action, row.id);
            remember_item(observations, name);
        };
        // As a project tab's menu: an ellipsis on each item that opens a dialog
        // or asks first, and Remove apart (macOS menus).
        item("Open as Copy\xe2\x80\xa6", "action:open-copy", FileAction::open_copy);
        item("Duplicate\xe2\x80\xa6", "action:duplicate", FileAction::duplicate);
        if (!row.read_only) {
            item("Rename\xe2\x80\xa6", "action:rename", FileAction::rename);
            ImGui::Separator();
            item("Remove\xe2\x80\xa6", "action:remove", FileAction::remove);
        }
        sternbild::menu_end();
        ImGui::EndPopup();
    }
}

// Inspector: details on demand (Shneiderman) for the selected row, as a
// two-column definition list that scrolls on its own, over a fixed footer
// holding the one primary action (Fitts: a single target per column, always in
// the same place and never scrolled out of reach by a long summary).
void LandingInstrumentsView::draw_inspector() const {
    const InstrumentLoader* loader = ctx.loader;
    const bool any = loader && instruments.selected() >= 0 && instruments.selected() < loader->count();
    section_heading("Inspector", any ? loader->at(instruments.selected()).manifest.name.c_str() : "none selected");
    if (loader && ctx.stop_instrument) {
        for (const auto& closing : loader->closing_catalog_entries()) {
            ImGui::PushID(closing->manifest.id.c_str());
            ImGui::Text("Closing %s", closing->manifest.name.c_str());
            ImGui::SameLine();
            if (ImGui::Button("Stop")) ctx.stop_instrument(closing->manifest.id);
            ImGui::PopID();
        }
    }
    if (!any) {
        faint_line("Select an instrument.");
        return;
    }
    const InstrumentEntry& e = loader->at(instruments.selected());

    const auto* saved = saved_row(ctx, instruments.selected());
    if (saved && saved->read_only) faint_line("Original. Make a copy to rename or remove it.");

    // The footer is the plate and a padding above and below it; the list
    // takes the rest of the column.
    const float footer_h = kPlate + 2.0f * metric::pad;
    const float table_y = ImGui::GetCursorPosY();
    const float table_h =
        std::max(metric::row, ImGui::GetContentRegionAvail().y - footer_h);
    if (list_table("##inspector", 2, ImVec2(0.0f, table_h), ImGuiTableFlags_SizingFixedFit)) {
        draw_inspector_rows(e);
        sternbild::end_table();
    }
    ImGui::SetCursorPosY(table_y + table_h + metric::pad);
    draw_launch_footer(instruments.selected());
}

// The Launch plate (Open for a saved instrument). Enter on the list or
// command line does the same. The action is disabled when the
// row cannot launch, with the reason beside it in faint (honesty: a disabled
// control says why); one line, cut with an ellipsis, since the STATUS row
// carries the full text. A quarantined instrument says instead what brings it
// back: after a C++ exception (the stack unwound, nothing is corrupt) the
// Restart button that unloads and relaunches it; after a signal (memory
// may be corrupt) only a restart of Caliper itself.
void LandingInstrumentsView::draw_launch_footer(int index) const {
    const InstrumentLoader* loader = ctx.loader;
    if (!loader || index < 0 || index >= loader->count()) return;
    const InstrumentEntry& e = loader->at(index);
    const auto* saved = saved_row(ctx, index);
    const bool ready = LandingInstrumentModel::launchable(e) && !saved_unavailable(e);
    const float button_y = ImGui::GetCursorPosY();
    ImGui::BeginDisabled(!ready);
    if (caliper_ui::pressed("inspector:primary",
            sternbild::primary_button(saved ? "Open" : "Launch", ImVec2(0.0f, kPlate), "Enter")))
        instruments.request_launch(index);
    remember_rect(observations, "inspector:primary");
    ImGui::EndDisabled();
    if (saved && ctx.file_action) draw_file_actions(*saved);
    if (!ready && loader->restartable(index)) {
        // key_button sits on the plate's text baseline, so the two share a
        // line without any offset here.
        ImGui::SameLine(0.0f, metric::gap);
        if (sternbild::key_button("", "Restart"))
            instruments.request_restart(index);
    } else if (e.process && ctx.stop_instrument && e.status != InstrumentStatus::Active) {
        ImGui::SameLine(0.0f, metric::gap);
        if (ImGui::Button("Stop")) ctx.stop_instrument(e.manifest.id);
    } else if (!ready) {
        ImGui::SameLine(0.0f, metric::gap);
        const float text_h = ImGui::GetTextLineHeight();
        ImGui::SetCursorPosY(button_y + std::max(0.0f, (kPlate - text_h) * 0.5f));
        const char* reason = e.status == InstrumentStatus::Active ? "running"
                             : e.status == InstrumentStatus::Quarantined
                                 ? "restart Caliper to reload"
                             : e.status_text.empty() ? "not available"
                                                     : e.status_text.c_str();
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float w = std::max(1.0f, ImGui::GetContentRegionAvail().x);
        ImGui::PushStyleColor(ImGuiCol_Text, col::faint);
        ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), at,
                                  ImVec2(at.x + w, at.y + text_h), at.x + w, reason,
                                  nullptr, nullptr);
        ImGui::PopStyleColor();
        ImGui::Dummy(ImVec2(w, text_h));
    }
}

// The Inspector's definition rows: label (small uppercase secondary) left,
// value right, one row per manifest field, in manifest order.
void LandingInstrumentsView::draw_inspector_rows(const caliper_host::InstrumentEntry& e) const {
    const auto& m = e.manifest;
    ImFont* ui = sternbild::fonts().ui;
    ImFont* mono = sternbild::fonts().mono;

    ImGui::TableSetupColumn("Field", ImGuiTableColumnFlags_WidthFixed, 110.0f);
    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

    // A definition row: label (small uppercase secondary) left, value right.
    // The label is a size smaller than the value, so it is lowered onto the
    // value's baseline rather than sharing its top.
    const float label_dy = std::max(
        0.0f, ascent(ui, font_size::ui) - ascent(ui, font_size::ui_small));
    auto field = [label_dy](const char* name) {
        ImGui::TableNextRow(ImGuiTableRowFlags_None, metric::row);
        ImGui::TableNextColumn();
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + label_dy);
        sternbild::label(name);
        ImGui::TableNextColumn();
    };
    // Service lists: one id per line in mono, each line its own item so the
    // row grows with the list; an empty list says "none" in faint.
    auto list = [&](const std::vector<std::string>& items) {
        if (items.empty()) cell_text("none", mono, font_size::mono, col::faint);
        for (const auto& s : items)
            cell_text(s.c_str(), mono, font_size::mono, col::parchment);
    };
    // Optional strings: absent values are said, not left blank.
    auto mono_value = [&](const std::string& s, const char* absent) {
        if (s.empty()) cell_text(absent, mono, font_size::mono, col::faint);
        else cell_text(s.c_str(), mono, font_size::mono, col::parchment);
    };

    field("Name");
    cell_wrapped(m.name.c_str(), ui, font_size::ui, col::parchment);
    field("Id");
    mono_value(m.id, "unknown");
    field("Version");
    mono_value(m.version, "unknown");
    field("Tag");
    if (m.tag.empty()) cell_text("none", ui, font_size::ui, col::faint);
    else cell_text(m.tag.c_str(), ui, font_size::ui, col::parchment);
    if (m.kind == InstrumentKind::Blueprint) {
        // A blueprint-based instrument is data: its kind, its blueprint's facts and its
        // file, in place of a library's epoch, services and binary.
        field("Kind");
        cell_text("blueprint", mono, font_size::mono, col::parchment);
        BlueprintInstrumentFacts facts;
        const bool known = !e.blueprint_path.empty() && ctx.blueprint_facts && ctx.blueprint_facts(e, &facts);
        if (known && facts.error.empty()) {
            field("Blueprint format");
            cell_text(std::to_string(facts.format).c_str(), mono, font_size::mono, col::parchment);
            field("Panels");
            cell_text(std::to_string(facts.panels).c_str(), mono, font_size::mono, col::parchment);
            field("Sources");
            cell_text(std::to_string(facts.sources).c_str(), mono, font_size::mono, col::parchment);
        }
        field("Min host");
        mono_value(m.min_host, "none");
        field("Blueprint");
        const std::string blueprint = e.blueprint_path.empty() ? std::string("missing")
                                 : ctx.shown_path       ? ctx.shown_path(e.blueprint_path)
                                                        : e.blueprint_path;
        cell_wrapped(blueprint.c_str(), mono, font_size::mono, col::faint);
        field("Status");
        cell_text(status_word(e.status), ui, font_size::ui, status_colour(e.status));
        if (!LandingInstrumentModel::launchable(e) && !e.status_text.empty())
            cell_wrapped(e.status_text.c_str(), ui, font_size::ui, col::faint);
        else if (known && !facts.error.empty())
            cell_wrapped(facts.error.c_str(), ui, font_size::ui, col::faint);
        field("Summary");
        if (m.summary.empty()) cell_text("none", ui, font_size::ui, col::faint);
        else cell_wrapped(m.summary.c_str(), ui, font_size::ui, col::parchment);
        return;
    }
    field("ABI epoch");
    cell_text(std::to_string(m.abi_epoch).c_str(), mono, font_size::mono,
              col::parchment);
    field("Min host");
    mono_value(m.min_host, "none");
    field("Libtorch");
    mono_value(m.torch, "none");
    field("Required");
    list(m.required_services);
    field("Optional");
    list(m.optional_services);
    field("Data schema");
    mono_value(m.data_schema ? std::to_string(m.data_schema) : std::string(),
               "none");
    field("SDK");
    mono_value(m.sdk, "unknown");
    field("Binary");
    cell_wrapped(e.dylib_path.empty() ? "missing" : e.dylib_path.c_str(), mono,
                 font_size::mono, col::faint);
    field("Status");
    cell_text(status_word(e.status), ui, font_size::ui, status_colour(e.status));
    if (!LandingInstrumentModel::launchable(e) && !e.status_text.empty())
        cell_wrapped(e.status_text.c_str(), ui, font_size::ui, col::faint);
    field("Summary");
    if (m.summary.empty()) cell_text("none", ui, font_size::ui, col::faint);
    else cell_wrapped(m.summary.c_str(), ui, font_size::ui, col::parchment);
}
