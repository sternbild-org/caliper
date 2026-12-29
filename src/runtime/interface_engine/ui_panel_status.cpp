// Draw each status in the current panel and report the stage of a retained frame.
#include "runtime/interface_engine/ui_panel_status.h"

#include "protocol/base/load_log.h"
#include "protocol/caliper_codes.gen.h"
#include "runtime/interface_engine/ui_panel_loading.h"
#include "runtime/interface_engine/ui_snapshot_filter.h"
#include "runtime/loading/load_frame.h"
#include "runtime/loading/loading_run.h"
#include "runtime/loading/view_loading.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace caliper_ui {
namespace {

ImFont* font_or_current(ImFont* font) {
    return font ? font : ImGui::GetFont();
}

}  // namespace

void draw_ui_loading_state(ImVec2 rect_min, ImVec2 rect_max,
                           const caliper::SourceGate& gate, const UiLookColors& look,
                           const caliper::LoadStage* work, bool held) {
    const auto* run_stage = caliper_host::ViewLoading::panel_run_stage();
    const bool prefer_run_stage = run_stage != nullptr && (!work || work->id == caliper::LoadStageId::frame);
    const caliper::RunPhase phase = gate.unavailable ? caliper_host::LoadingRun::phase() : caliper::RunPhase::none;
    const bool active_launch =
        gate.unavailable && !gate.fault && phase != caliper::RunPhase::ended && prefer_run_stage && run_stage->active_run;
    if (work) caliper_host::ViewLoading::observe(*work, held);
    if (prefer_run_stage && (!gate.unavailable || active_launch))
        caliper_host::ViewLoading::observe(run_stage->stage, held);
    caliper_host::ViewLoading::observe(gate, held);
    if (held && !gate.unavailable) return;
    if (const caliper_host::LoadSurface* instead = caliper_host::LoadingRun::instead()) {
        draw_load_surface(rect_min, rect_max, *instead, look);
        return;
    }
    if (!gate.unavailable && caliper_host::ViewLoading::project()) {
        caliper_host::ViewLoading::note_panel_loading_surface();
        return;
    }
    // A run that starts can compile the panel's programs, and the panel then shows that work.
    const auto text = caliper::panel_wait_text(gate, caliper_host::LoadingRun::attached(), caliper_host::LoadingRun::state());
    if (text && (text->run || !active_launch)) {
        draw_load_surface(rect_min, rect_max, {text->title, text->detail, 0, 0, false, true}, look);
        return;
    }
    if (gate.unavailable && caliper_host::ViewLoading::project()) {
        caliper_host::ViewLoading::note_panel_loading_surface();
        return;
    }
    // Standalone gates (including WebAssembly mounts) live in their panel's ImGui window.
    ImGuiStorage* store = ImGui::GetStateStorage();
    const auto frame_id = ImGui::GetID("##loading-frame");
    const auto stage_id = ImGui::GetID("##loading-stage");
    const auto since_id = ImGui::GetID("##loading-since");
    const auto fill_id = ImGui::GetID("##loading-fill");
    const int frame = ImGui::GetFrameCount();
    const auto stage = prefer_run_stage ? run_stage->stage : (work ? *work : caliper::source_load_stage(gate));
    UiPanelLoading loading(store->GetInt(frame_id, -1), store->GetInt(stage_id, -1),
                           store->GetFloat(since_id), store->GetFloat(fill_id));
    auto fraction = stage.fraction();
    if (!fraction && prefer_run_stage && !gate.unavailable && gate.total > 0 && gate.ready > 0)
        fraction = caliper::source_load_stage(gate).fraction();
    if (loading.advance(frame, stage.id, ImGui::GetTime(), fraction))
        store->SetFloat(since_id, loading.since());
    store->SetInt(frame_id, loading.last_frame());
    store->SetInt(stage_id, loading.stage_id());
    store->SetFloat(fill_id, loading.fill());
    const char* title = gate.unavailable ? "View Loading" : caliper::source_gate_title(gate);
    const std::string detail = prefer_run_stage ? caliper_host::format_panel_run_reason(*run_stage) : stage.description();
    const bool show_elapsed =
        !(prefer_run_stage && std::isfinite(run_stage->elapsed_s) && run_stage->elapsed_s >= 0.0);
    draw_load_surface(rect_min, rect_max,
                      {title, detail, loading.fill(), ImGui::GetTime() - loading.since(),
                       !fraction || *fraction == 0, false, false, show_elapsed},
                      look);
}

void draw_load_surface(ImVec2 rect_min, ImVec2 rect_max,
                       const caliper_host::LoadSurface& surface, const UiLookColors& look) {
    caliper_host::ViewLoading::note_panel_loading_surface();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float width = std::max(1.0f, std::min(360.0f, rect_max.x - rect_min.x - 32.0f));
    const float x = rect_min.x + (rect_max.x - rect_min.x - width) * 0.5f;
    const float y = rect_min.y + (rect_max.y - rect_min.y) * 0.5f - 36.0f;
    ImFont* font = font_or_current(look.ui_font);
    const float size = look.ui_size;
    const ImU32 ground = look.ground ? look.ground : sternbild::col::ground;
    const ImU32 text = look.text ? look.text : sternbild::col::parchment;
    const ImU32 secondary = look.secondary ? look.secondary : sternbild::col::secondary;
    dl->PushClipRect(rect_min, rect_max, true);
    dl->AddRectFilled(rect_min, rect_max, ground);
    dl->AddText(font, size, ImVec2(x, y), text, surface.title.c_str());
    std::string detail = surface.detail;
    if (!surface.stopped) {
        const ImVec2 start{x, y + 30}, end{x + width, y + 36};
        const ImU32 accent = look.accent ? look.accent : sternbild::col::bronze;
        dl->AddRectFilled(start, end, look.rule ? look.rule : sternbild::col::rule);
        const float clamped_fill = std::clamp(static_cast<float>(surface.fill), 0.0f, 1.0f);
        const float filled = x + width * clamped_fill;
        if (filled > x) dl->AddRectFilled(start, ImVec2(filled, end.y), accent);
        if (surface.activity) {
            // Keep the measured fill visible while the activity mark travels on its own track.
            const float offset = filled > x ? end.y - start.y : 0.0f;
            sternbild::activity_mark(dl, ImVec2(x, start.y + offset), ImVec2(end.x, end.y + offset),
                               accent, look.text_scale);
            if (surface.show_elapsed) {
                char elapsed[48];
                std::snprintf(elapsed, sizeof elapsed, "  (%.1f s)", surface.elapsed);
                detail += elapsed;
            }
        }
    }
    dl->AddText(font, look.small_size, ImVec2(x, y + 48), secondary, detail.c_str(), nullptr, width);
    dl->PopClipRect();
}

void draw_ui_held_mark(ImVec2 rect_min, ImVec2 rect_max, std::int64_t shown_step,
                       const caliper::LoadStage& stage, const UiLookColors& look, ImDrawList* dl) {
    if (!dl) dl = ImGui::GetWindowDrawList();
    if (!dl || rect_max.x - rect_min.x < 24.0f || rect_max.y - rect_min.y < 16.0f) return;
    ImFont* font = font_or_current(look.ui_font);
    const float size = look.small_size;
    const float s = look.text_scale;
    const std::string text = "Step " + std::to_string(shown_step) + "  \xC2\xB7  " + stage.description();
    const float pad_x = std::round(8.0f * s), pad_y = std::round(4.0f * s), dot = std::round(3.0f * s);
    const float inset = std::round(6.0f * s);
    const float max_text = std::max(0.0f, rect_max.x - rect_min.x - 2.0f * inset - 3.0f * pad_x - 2.0f * dot);
    const ImVec2 ts = font->CalcTextSizeA(size, max_text, 0.0f, text.c_str());
    const float w = std::min(ts.x, max_text) + 3.0f * pad_x + 2.0f * dot;
    const float h = ts.y + 2.0f * pad_y;
    const ImVec2 a(std::round(rect_max.x - inset - w), std::round(rect_max.y - inset - h));
    const ImVec2 b(std::round(rect_max.x - inset), std::round(rect_max.y - inset));
    dl->PushClipRect(rect_min, rect_max, true);
    dl->AddRectFilled(a, b, look.plate ? look.plate : sternbild::col::plate);
    dl->AddRect(a, b, look.rule ? look.rule : sternbild::col::rule);
    dl->AddCircleFilled(ImVec2(a.x + pad_x + dot, (a.y + b.y) * 0.5f), dot, sternbild::col::status_wait);
    const ImVec4 clip(a.x, a.y, b.x - pad_x, b.y);
    dl->AddText(font, size, ImVec2(a.x + 2.0f * pad_x + 2.0f * dot, a.y + pad_y),
                look.secondary ? look.secondary : sternbild::col::secondary, text.c_str(), nullptr, 0.0f, &clip);
    dl->PopClipRect();
}

std::optional<caliper::LoadStage> ui_other_step_stage(std::optional<std::int64_t> shown_step,
                                                      const UiFrameInput& input, const caliper::SourceGate& gate,
                                                      std::optional<std::int64_t> drawn_step) {
    if (!shown_step) return std::nullopt;
    if (!input.page_cursor) {
        const auto step = ui_cursor_step(input);
        // A frame that was drawn for this cursor can have older data, when its sources have no newer step.
        if (!step || step == shown_step ||
            (step == drawn_step && gate.complete() && gate.step == shown_step)) return std::nullopt;
    }
    // Complete sources of an earlier snapshot still wait for the snapshot of the cursor.
    return input.page_cursor && gate.complete()
        ? caliper::LoadStage{caliper::LoadStageId::sources, "Receiving sources"}
        : caliper::source_load_stage(gate);
}

void draw_ui_recompute_bar(ImVec2 rect_min, ImVec2 rect_max,
                           const caliper::LoadStage& stage, const UiLookColors& look,
                           ImDrawList* dl) {
    if (!dl) dl = ImGui::GetWindowDrawList();
    if (!dl || rect_max.x - rect_min.x < 8.0f || rect_max.y - rect_min.y < 8.0f) return;
    caliper_host::ViewLoading::note_panel_loading_surface();
    const float s = look.text_scale > 0.0f ? look.text_scale : 1.0f;
    const float h = std::max(2.0f, std::round(3.0f * s));
    const ImVec2 start = rect_min;
    const ImVec2 end(rect_max.x, std::min(rect_max.y, rect_min.y + h));
    dl->PushClipRect(rect_min, rect_max, true);
    dl->AddRectFilled(start, end, look.plate ? look.plate : sternbild::col::plate);
    const auto frac = stage.fraction();
    if (frac && *frac > 0.0) {
        const float filled = start.x + (end.x - start.x) * static_cast<float>(std::clamp(*frac, 0.0, 1.0));
        if (filled > start.x) dl->AddRectFilled(start, ImVec2(filled, end.y), sternbild::col::status_wait);
    } else {
        sternbild::activity_mark(dl, start, end, sternbild::col::status_wait, s);
    }
    dl->PopClipRect();
}

void draw_ui_error_card(
    ImVec2 rect_min,
    ImVec2 rect_max,
    const UiDiagnostic& diag,
    const UiLookColors& look,
    std::string_view heading) {
    if (caliper_load::file) caliper_host::load_frame().error_card();
    const float w = rect_max.x - rect_min.x;
    const float h = rect_max.y - rect_min.y;
    if (w <= 1.0f || h <= 1.0f)
        return;

    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (!dl)
        return;
    caliper_host::ViewLoading::note_panel_loading_surface();

    const ImU32 ground = look.ground ? look.ground : sternbild::col::ground;
    const ImU32 plate = look.plate ? look.plate : sternbild::col::plate;
    const ImU32 secondary = look.secondary ? look.secondary : sternbild::col::secondary;

    ImFont* ui_font = font_or_current(look.ui_font);
    ImFont* mono_font = font_or_current(look.mono_font);
    const float ui_size = look.ui_size > 0.0f ? look.ui_size : 15.0f;
    const float small_size = look.small_size > 0.0f ? look.small_size : 13.0f;
    const float mono_size = look.mono_size > 0.0f ? look.mono_size : 13.0f;

    dl->PushClipRect(rect_min, rect_max, true);
    dl->AddRectFilled(rect_min, rect_max, ground);

    const std::string heading_str = heading.empty() ? std::string("UI piece error") : std::string(heading);
    std::string meta_str = diag.code.empty() ? std::string(caliper_codes::kProgramUiError) : diag.code;
    if (diag.line > 0) {
        meta_str += "  line " + std::to_string(diag.line);
        if (diag.column > 0)
            meta_str += ":" + std::to_string(diag.column);
    }

    const float outer_inset = std::min(16.0f, std::min(w, h) * 0.1f);
    const float max_card_w = std::max(32.0f, std::min(w - 2.0f * outer_inset, 480.0f));
    const float pad_x = 14.0f;
    const float pad_y = 12.0f;
    const float accent_h = 4.0f;
    const float inner_w = std::max(16.0f, max_card_w - 2.0f * pad_x);

    const ImVec2 head_sz = ui_font->CalcTextSizeA(ui_size, FLT_MAX, inner_w, heading_str.c_str());
    const ImVec2 meta_sz = mono_font->CalcTextSizeA(mono_size, FLT_MAX, inner_w, meta_str.c_str());
    const ImVec2 msg_sz = diag.message.empty()
        ? ImVec2(0.0f, 0.0f)
        : ui_font->CalcTextSizeA(small_size, FLT_MAX, inner_w, diag.message.c_str());

    const float gap1 = 6.0f;
    const float gap2 = diag.message.empty() ? 0.0f : 8.0f;
    const float card_w = std::min(
        w - 2.0f * outer_inset,
        std::ceil(std::max({head_sz.x, meta_sz.x, std::min(msg_sz.x, inner_w), 180.0f})) + 2.0f * pad_x + 2.0f);
    const float wrap_w_est = std::max(16.0f, std::round(card_w) - 2.0f * pad_x);
    const ImVec2 msg_sz_final = diag.message.empty()
        ? ImVec2(0.0f, 0.0f)
        : ui_font->CalcTextSizeA(small_size, FLT_MAX, wrap_w_est, diag.message.c_str());
    const float content_h = head_sz.y + gap1 + meta_sz.y + gap2 + std::min(msg_sz_final.y, small_size * 8.0f);
    const float card_h = std::min(
        h - 2.0f * outer_inset,
        std::ceil(accent_h + 2.0f * pad_y + content_h));

    const float card_x = std::round(rect_min.x + std::max(outer_inset, (w - card_w) * 0.5f));
    const float card_y = std::round(rect_min.y + std::max(outer_inset, (h - card_h) * 0.5f));
    const ImVec2 card_min(card_x, card_y);
    const ImVec2 card_max(std::min(rect_max.x - 1.0f, card_x + std::round(card_w)),
                          std::min(rect_max.y - 1.0f, card_y + std::round(card_h)));

    dl->AddRectFilled(card_min, card_max, plate);
    dl->AddRectFilled(
        card_min,
        ImVec2(card_max.x, std::min(card_max.y, card_min.y + accent_h)),
        sternbild::col::status_error);
    dl->AddRect(card_min, card_max, sternbild::col::status_error, 0.0f, 1.0f);

    const float text_x = card_min.x + pad_x;
    const float wrap_w = std::max(16.0f, (card_max.x - card_min.x) - 2.0f * pad_x);
    float y = card_min.y + accent_h + pad_y;

    dl->AddText(ui_font, ui_size, ImVec2(text_x, y), sternbild::col::error_text,
                heading_str.c_str(), heading_str.c_str() + heading_str.size(), wrap_w);
    y += head_sz.y + gap1;

    dl->AddText(mono_font, mono_size, ImVec2(text_x, y), sternbild::col::error_text,
                meta_str.c_str(), meta_str.c_str() + meta_str.size(), wrap_w);
    y += meta_sz.y + gap2;

    if (!diag.message.empty() && y < card_max.y - 4.0f) {
        dl->PushClipRect(ImVec2(text_x, y), ImVec2(card_max.x - pad_x, card_max.y - 4.0f), true);
        dl->AddText(ui_font, small_size, ImVec2(text_x, y), secondary,
                    diag.message.c_str(), diag.message.c_str() + diag.message.size(), wrap_w);
        dl->PopClipRect();
    }

    dl->PopClipRect();
}

void draw_ui_slow_frame_mark(
    ImVec2 rect_min,
    ImVec2 rect_max,
    double frame_ms,
    const UiLookColors& look,
    ImDrawList* draw_list) {
    const float w = rect_max.x - rect_min.x;
    const float h = rect_max.y - rect_min.y;
    if (w <= 24.0f || h <= 16.0f)
        return;

    ImDrawList* dl = draw_list ? draw_list : ImGui::GetWindowDrawList();
    if (!dl)
        return;

    char label[48];
    const long long rounded_ms = std::max<long long>(1, static_cast<long long>(std::llround(frame_ms)));
    std::snprintf(label, sizeof label, "Slow %lld ms", rounded_ms);

    ImFont* mono_font = font_or_current(look.mono_font);
    const float mono_size = look.mono_size > 0.0f ? look.mono_size : 13.0f;
    const ImVec2 text_sz = mono_font->CalcTextSizeA(mono_size, FLT_MAX, 0.0f, label);

    const float pad_x = 7.0f;
    const float pad_y = 3.0f;
    const float inset = 6.0f;
    const float pill_w = std::ceil(text_sz.x + 2.0f * pad_x);
    const float pill_h = std::ceil(text_sz.y + 2.0f * pad_y);
    const float x1 = std::floor(rect_max.x - inset);
    const float y0 = std::floor(rect_min.y + inset);
    const float x0 = std::max(rect_min.x + 2.0f, x1 - pill_w);
    const float y1 = std::min(rect_max.y - 2.0f, y0 + pill_h);
    if (x1 <= x0 + 4.0f || y1 <= y0 + 4.0f)
        return;

    const ImU32 plate = look.plate ? look.plate : sternbild::col::plate;
    const ImU32 warn = sternbild::col::warning;

    dl->PushClipRect(rect_min, rect_max, true);
    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), plate);
    dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), warn, 0.0f, 1.0f);
    dl->AddText(mono_font, mono_size, ImVec2(x0 + pad_x, y0 + pad_y), warn, label);
    dl->PopClipRect();
}

}  // namespace caliper_ui
