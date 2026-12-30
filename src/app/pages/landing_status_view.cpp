// Show the latest event or pending label beside the host and instrument facts.
#include "app/pages/landing_status_view.h"

#include "app/pages/host_status_items.h"
#include "app/pages/landing_controls.h"
#include "app/pages/landing_instrument_model.h"
#include "core/platform/device_query.h"
#include "protocol/base/machine_budget.h"
#include "runtime/ui/control_press.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"
#include "runtime/ui/window_bars.h"
#include "runtime/ui/work_area.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

namespace {

using namespace landing_controls;
using caliper_host::InstrumentStatus;
namespace col = sternbild::col;
namespace metric = sternbild::metric;
namespace font_size = sternbild::font_size;

std::string gigabytes(uint64_t bytes) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.1f GB",
                  (double)bytes / (1024.0 * 1024.0 * 1024.0));
    return buf;
}

// The Event Log's When column: relative, coarse, recomputed every frame, so it
// never needs a clock and never shows a time zone (VS Code Output, Datadog logs).
std::string ago(double seconds) {
    char buf[32];
    if (seconds < 5.0) return "just now";
    if (seconds < 60.0)
        std::snprintf(buf, sizeof buf, "%d s ago", (int)seconds);
    else if (seconds < 3600.0)
        std::snprintf(buf, sizeof buf, "%d min ago", (int)(seconds / 60.0));
    else if (seconds < 86400.0)
        std::snprintf(buf, sizeof buf, "%d h ago", (int)(seconds / 3600.0));
    else
        std::snprintf(buf, sizeof buf, "%d d ago", (int)(seconds / 86400.0));
    return buf;
}

}  // namespace

// ============================================================================
// Event Log
// ============================================================================

// Event Log behind the status bar (JetBrains: the status bar shows the newest
// event, and a click opens the Event Log): the newest event at the bar's left,
// cut to the room that the bar's facts leave, and a click on it opens or closes
// the Event Log window over the content area's lower half with the log as a
// table (When, Event, Object, Detail), newest first and with a relative When.
// The status bar opens the event history.
void LandingStatusView::draw_event_log(const Frame& ctx, float room) {
    // The newest entry that is not the person's own action, which the log
    // keeps but the start screen does not show: on Home no instrument is
    // current (the JetBrains Welcome window shows no project or file).
    const auto* newest = ctx.log.newest_event();
    status_event_.clear();
    // With no entry to show, the place reads "Event Log", so the window always
    // opens from the same place, also when the log holds only the person's own
    // actions (JetBrains keeps its Event Log in the status bar with or without
    // news).
    std::string text = "Event Log";
    if (!ctx.pending.empty()) {
        status_event_ = text = ctx.pending;
    } else if (newest) {
        text = newest->event;
        if (!newest->object.empty()) text += "  " + newest->object;
        status_event_ = text;
    }
    ImGui::PushFont(sternbild::fonts().ui, font_size::ui_small);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetFrameHeight();
    const float w = std::max(1.0f, std::min(ImGui::CalcTextSize(text.c_str()).x, room));
    if (caliper_ui::pressed("status:event",
            ImGui::InvisibleButton("##newest_event", ImVec2(w, h)))) event_log_open_ = !event_log_open_;
    remember_rect(ctx.observations, "status:event");
    const bool hovered = ImGui::IsItemHovered();
    if (newest) ImGui::SetItemTooltip("Event Log");
    const float ty = at.y + ImGui::GetStyle().FramePadding.y;
    ImGui::PushStyleColor(ImGuiCol_Text, hovered || event_log_open_ ? col::parchment : newest ? col::secondary : col::faint);
    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), ImVec2(at.x, ty), ImVec2(at.x + w, ty + h), at.x + w,
                              text.c_str(), nullptr, nullptr);
    ImGui::PopStyleColor();
    ImGui::PopFont();
    if (!event_log_open_) return;

    const ImRect area = caliper_host::work_area();
    const float x0 = ctx.content_rect[2] > ctx.content_rect[0] ? ctx.content_rect[0] : area.Min.x;
    const float half = std::floor(area.GetHeight() * 0.5f);
    ImGui::SetNextWindowPos(ImVec2(x0, area.Max.y - half), ImGuiCond_Appearing);
    ImGui::SetNextWindowSize(ImVec2(area.Max.x - x0, half), ImGuiCond_Appearing);
    if (ImGui::Begin("Event Log", &event_log_open_,
                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking)) {
        const ImVec2 mn = ImGui::GetWindowPos();
        const ImVec2 size = ImGui::GetWindowSize();
        ctx.observations.record("event-log", mn.x, mn.y, size.x, size.y);
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            event_log_open_ = false;
        ImFont* ui = sternbild::fonts().ui;
        ImFont* mono = sternbild::fonts().mono;
        if (!ctx.pending.empty()) ImGui::TextUnformatted(ctx.pending.c_str());
        const auto& lines = ctx.log.lines();
        if (lines.empty()) {
            if (ctx.pending.empty()) faint_line("No events.");
        } else if (sternbild::begin_table("##event_log", 4, ImVec2(0.0f, 0.0f),
                                          ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollX)) {
            // When is as wide as its widest value ("59 min ago"), so the column
            // never jitters as the times tick over.
            ImGui::PushFont(mono, font_size::mono);
            const float when_w = ImGui::CalcTextSize("59 min ago").x;
            ImGui::PopFont();
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("When", ImGuiTableColumnFlags_WidthFixed, when_w);
            ImGui::TableSetupColumn("Event", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn("Object", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn("Detail", ImGuiTableColumnFlags_WidthFixed);
            sternbild::table_header_row();
            const double now = LandingEventLog::now_epoch();
            ImGuiListClipper clipper;
            clipper.Begin((int)lines.size(), metric::row);
            while (clipper.Step()) {
                for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
                    const auto& line = lines[lines.size() - 1 - (size_t)r];   // newest first
                    ImGui::TableNextRow(ImGuiTableRowFlags_None, metric::row);
                    ImGui::TableNextColumn();
                    cell_text(ago(std::max(0.0, now - line.time_sec)).c_str(), mono, font_size::mono, col::faint);
                    ImGui::TableNextColumn();
                    cell_text(line.event.c_str(), ui, font_size::ui, col::parchment);
                    ImGui::TableNextColumn();
                    cell_text(line.object.c_str(), mono, font_size::mono, col::parchment);
                    ImGui::TableNextColumn();
                    cell_text(line.detail.c_str(), mono, font_size::mono, col::secondary);
                }
            }
            sternbild::end_table();
        }
    }
    ImGui::End();
}

// ============================================================================
// Status bar
// ============================================================================

// Status bar (VS Code / JetBrains): the machine at a glance, always in the
// same place: backend, device, memory, what is installed. Facts only: every
// action is a key button in the command bar or a section, so none appears
// twice.
void LandingStatusView::draw_status_bar(const Frame& ctx) {
    const auto& dev = caliper_host::device_info();
    static const uint64_t total_memory = caliper_host::machine_budget_detail::physical_memory_bytes();

    sternbild::status_bar_begin();
    // The newest event at the bar's left, in the room that the facts, placed
    // at the right end by their width last frame, leave.
    const float bar_x = ImGui::GetCursorScreenPos().x;
    const float avail = ImGui::GetContentRegionAvail().x;
    draw_event_log(ctx, std::max(0.0f, avail - status_facts_w_ - metric::gap));
    if (status_facts_w_ > 0.0f) {
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::SetCursorScreenPos(ImVec2(std::max(ImGui::GetCursorScreenPos().x + metric::gap,
                                                  bar_x + avail - status_facts_w_),
                                         ImGui::GetCursorScreenPos().y));
    }
    const float facts_x = ImGui::GetCursorScreenPos().x;
    // status_item() places itself after the previous item, dot-separated.
    for (const auto& item : host_status_items(ctx.renderer_name)) sternbild::status_item(item.text.c_str(), item.color);
    if (total_memory > 0) {
        sternbild::status_item((gigabytes(total_memory) + " RAM").c_str());
    }
    // free_memory_hint is the device's working-set budget (Metal reports its
    // recommendedMaxWorkingSetSize), not free memory, so it is named that.
    if (dev.free_memory_hint > 0) {
        const std::string budget = gigabytes(dev.free_memory_hint) + " GPU budget";
        sternbild::status_item(budget.c_str());
    }
    if (ctx.loader) {
        int unavailable = 0;
        // A shadowed copy is another copy of a listed instrument, not an
        // instrument of its own.
        int n = 0;
        for (int i = 0; i < ctx.loader->count(); ++i) {
            const InstrumentStatus s = ctx.loader->at(i).status;
            // The open project's own instruments are in its workspace.
            if (s == InstrumentStatus::Shadowed || LandingInstrumentModel::project_instrument(*ctx.loader, i)) continue;
            n++;
            unavailable += (s != InstrumentStatus::Ready && s != InstrumentStatus::Active);
        }
        char text[64];
        std::snprintf(text, sizeof text,
                      n == 1 ? "%d instrument" : "%d instruments", n);
        sternbild::status_item(text);
        if (unavailable > 0) {
            std::snprintf(text, sizeof text, "%d unavailable", unavailable);
            sternbild::status_item(text);
        }
    }
    status_facts_w_ = ImGui::GetItemRectMax().x - facts_x;

    sternbild::status_bar_end();
}
