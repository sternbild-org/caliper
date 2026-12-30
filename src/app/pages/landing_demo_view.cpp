// The featured card and the inspector use the same demo action.
#include "app/pages/landing_demo_view.h"

#include "app/pages/demo_feature_guidance.h"
#include "app/shell/demo_workspace.h"
#if CALIPER_WITH_BUILDER
#include "runtime/loading/workspace_loading.h"
#endif
#include "app/pages/landing_controls.h"
#include "runtime/ui/control_press.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace {

using namespace landing_controls;
namespace col = sternbild::col;
namespace font_size = sternbild::font_size;
namespace metric = sternbild::metric;
namespace tokens = sternbild::tokens;

using caliper_host::BuiltInDemo;
using caliper_host::demo_missing_feature_message;
using caliper_host::join_demo_fields;

std::string demo_status_text(const LandingScreen::DemoEntry& entry) {
    if (!entry.demo.status.empty()) return entry.demo.status;
    if (!entry.installing_feature.empty()) return "Installing " + entry.installing_feature + "...";
    if (entry.checking) return "Checking...";
    if (!entry.missing_features.empty()) return "Needs " + join_demo_fields(entry.missing_features, ", ");
    return "Ready";
}

ImU32 demo_status_colour(const LandingScreen::DemoEntry& entry) {
    if (!entry.installing_feature.empty()) return col::live_mark;
    if (entry.checking) return col::secondary;
    if (!entry.missing_features.empty()) return col::warning;
    return col::secondary;
}

bool is_mnist_demo(const BuiltInDemo& demo) {
    return demo.id == "mnist" && demo.demo_dir.empty();
}

}  // namespace

const LandingDemoView::DemoEntry* LandingDemoView::featured() const {
    const auto mnist = std::find_if(ctx.demos.begin(), ctx.demos.end(), [](const DemoEntry& entry) {
        return is_mnist_demo(entry.demo);
    });
    return mnist == ctx.demos.end() ? nullptr : &*mnist;
}

void LandingDemoView::draw_demo_questions(const BuiltInDemo& demo) {
    if (demo.part_names.empty()) return;
    section_heading("Instruments", nullptr);
    ImFont* ui = sternbild::fonts().ui;
    for (size_t i = 0; i < demo.part_names.size(); ++i) {
        cell_wrapped(demo.part_names[i].c_str(), ui, font_size::ui, col::parchment);
#if CALIPER_WITH_BUILDER
        if (demo.part_ids.size() == demo.part_names.size()) {
            if (const auto* guide = caliper_host::mnist_instrument_guide(demo.part_ids[i])) {
                const std::string question(guide->question);
                cell_wrapped(question.c_str(), ui, font_size::ui_small, col::secondary);
            }
        }
#endif
        ImGui::Spacing();
    }
}

void LandingDemoView::draw_inspector() const {
    if (const DemoEntry* demo = demos.find_selected(ctx.demos)) draw_demo_inspector(*demo);
    else {
        section_heading("Inspector", "none selected");
        faint_line("Select a demo.");
    }
}

void LandingDemoView::draw_featured_demo(const DemoEntry& entry) const {
    const std::string title = entry.demo.title + " Demo";
    section_heading(title.c_str(), nullptr);
    if (!entry.demo.summary.empty())
        cell_wrapped(entry.demo.summary.c_str(), sternbild::fonts().ui, font_size::ui, col::parchment);
    draw_demo_action(entry, true);
    if (!entry.install_note.empty())
        cell_wrapped(entry.install_note.c_str(), sternbild::fonts().ui, font_size::ui_small, col::warning);
    ImGui::Dummy(ImVec2(0.0f, metric::pad));
}

// Demos (JetBrains Learn, VS Code Walkthroughs, Rerun Examples): the built-in
// demos with title, parts and readiness status. A click selects, a double
// click or Enter launches a ready demo. A demo keeps its own workspace under
// app data and does not enter the recent projects.
void LandingDemoView::draw_demos() const {
    ImFont* ui = sternbild::fonts().ui;
    {
        const std::string subtitle = ctx.demos.size() == 1 ? std::string("1 demo")
                                                           : std::to_string(ctx.demos.size()) + " demos";
        section_heading("Demos", subtitle.c_str());
    }
    const float height = std::max(kEmptyTableSize.y, ImGui::GetContentRegionAvail().y);
    if (!list_table("##demos", 3, ImVec2(0.0f, height),
                                ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoSavedSettings))
        return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Demo", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoHide, 96.0f);
    ImGui::TableSetupColumn("Parts", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthStretch, 1.25f);
    sternbild::table_header_row(/*top_rule=*/false);   // the heading's rule stands in for it
    for (const size_t idx : demos.rows()) {
        const DemoEntry& entry = ctx.demos[idx];
        const BuiltInDemo& d = entry.demo;
        const bool selected = !demos.selected().empty() && demos.selected() == d.id;
        ImGui::PushID(d.id.c_str());
        ImGui::TableNextRow(ImGuiTableRowFlags_None, metric::row);
        ImGui::TableNextColumn();
        const float cell_x = ImGui::GetCursorPosX();
        bool double_clicked = false;
        if (caliper_ui::pressed("demo:" + d.id, teal_row("##demo", selected, &double_clicked))) demos.select(d.id);
        {
            const ImVec2 mn = ImGui::GetItemRectMin();
            const ImVec2 mx = ImGui::GetItemRectMax();
            observations.record("demo:" + d.id, mn.x, mn.y, mx.x - mn.x, mx.y - mn.y);
        }
        if (double_clicked) activate(entry);
        if (selected && navigation.scroll_requested()) {
            const ImVec2 clip_min = ImGui::GetWindowDrawList()->GetClipRectMin();
            const ImVec2 clip_max = ImGui::GetWindowDrawList()->GetClipRectMax();
            if (ImGui::GetItemRectMin().y < clip_min.y || ImGui::GetItemRectMax().y > clip_max.y)
                ImGui::SetScrollHereY(0.5f);
            navigation.clear_scroll();
        }
        ImGui::SameLine();
        ImGui::SetCursorPosX(cell_x);
        cell_text(d.title.c_str(), ui, font_size::ui, col::parchment);
        ImGui::TableNextColumn();
        const std::string parts = d.part_names.empty() ? std::string("none")
                                                       : join_demo_fields(d.part_names, ", ");
        clipped_text(parts.c_str(), ui, font_size::ui, col::secondary, ImGui::GetContentRegionAvail().x);
        ImGui::TableNextColumn();
        const std::string status = demo_status_text(entry);
        const ImU32 colour = demo_status_colour(entry);
        cell_text(status.c_str(), ui, font_size::ui, selected && colour == col::live_mark ? col::parchment : colour);
        ImGui::PopID();
    }
    if (demos.rows().empty())
        empty_row(ctx.demos.empty() ? "No demos." : ("No demos match \"" + command + "\".").c_str());
    sternbild::end_table();
}

void LandingDemoView::draw_demo_inspector(const DemoEntry& entry) const {
    const BuiltInDemo& demo = entry.demo;
    ImFont* ui = sternbild::fonts().ui;
    section_heading("Inspector", demo.title.c_str());
    if (!demo.summary.empty()) cell_wrapped(demo.summary.c_str(), ui, font_size::ui, col::parchment);
    draw_demo_action(entry, false);

    if (!entry.missing_features.empty()) {
        observations.set_inspector_text("Python feature '" + join_demo_fields(entry.missing_features, "', '") +
                                         "' (caliper setup " + join_demo_fields(entry.missing_features, " ") + ")");
        cell_wrapped(observations.inspector_text().c_str(), ui, font_size::ui_small, col::warning);
        const std::string help = demo_missing_feature_message(demo.title, entry.missing_features);
        cell_wrapped(help.c_str(), ui, font_size::ui_small, col::secondary);
    } else if (!demo.python_features.empty() && !entry.checking && entry.installing_feature.empty()) {
        const std::string installed = "Installed Python features: " + join_demo_fields(demo.python_features, ", ");
        cell_wrapped(installed.c_str(), ui, font_size::ui_small, col::secondary);
    }
    if (!demo.status.empty())
        cell_wrapped(demo.status.c_str(), ui, font_size::ui_small, demo_status_colour(entry));
    if (!entry.install_note.empty())
        cell_wrapped(entry.install_note.c_str(), ui, font_size::ui_small, col::warning);

    if (is_mnist_demo(demo)) {
        ImGui::Dummy(ImVec2(0.0f, metric::pad));
        draw_demo_questions(demo);
    } else if (!demo.part_names.empty()) {
        ImGui::Dummy(ImVec2(0.0f, metric::pad));
        section_heading("Instruments", nullptr);
        const std::string parts = join_demo_fields(demo.part_names, ", ");
        cell_wrapped(parts.c_str(), ui, font_size::ui, col::secondary);
    }
}

void LandingDemoView::draw_demo_action(const DemoEntry& entry, bool featured) const {
    const BuiltInDemo& demo = entry.demo;
    std::string label = featured ? "Launch " + demo.title : "Launch";
    std::string note;
    const char* shortcut = featured ? nullptr : "Enter";
    bool enabled = demo.launchable && static_cast<bool>(ctx.launch_demo);
    const bool has_missing = !entry.missing_features.empty();
    const bool ready = enabled && entry.installing_feature.empty() && !entry.checking &&
                       !has_missing && !demo.update_required;
    if (!entry.installing_feature.empty()) {
        label = "Installing " + entry.installing_feature + "...";
        shortcut = nullptr;
        enabled = false;
    } else if (entry.checking) {
        enabled = false;
        note = "Checking the Python environment.";
    } else if (has_missing) {
        const std::string& feature = entry.missing_features.front();
        label = "Install " + title_case_word(feature);
        shortcut = nullptr;
        enabled = entry.can_install && static_cast<bool>(ctx.install_feature);
        note = (enabled ? "" : "Run ") + std::string("caliper setup ") + feature;
    } else if (demo.update_required) {
        label = "Update";
        shortcut = nullptr;
        enabled = static_cast<bool>(ctx.update_demo);
    }

    ImGui::BeginDisabled(!enabled);
    const bool native = featured ? sternbild::solid_button(label.c_str())
                                  : sternbild::primary_button(label.c_str(), ImVec2(0.0f, kPlate), shortcut);
    const bool pressed = caliper_ui::pressed(featured ? "home:demo-action" : "inspector:primary", native) ||
                         (ready && caliper_ui::pressed("demo-launch:" + demo.id, false));
    remember_item(observations, featured ? "home:demo-action" : "inspector:primary");
    if (ready) remember_item(observations, "demo-launch:" + demo.id);
    ImGui::EndDisabled();
    if (pressed) {
        navigation.clear_enter();
        if (has_missing) demos.request_install(entry.missing_features.front());
        else if (demo.update_required) demos.request_update(demo.id);
        else activate(entry);
    }
    if (!note.empty())
        cell_wrapped(note.c_str(), sternbild::fonts().ui, font_size::ui_small, col::secondary);
}
