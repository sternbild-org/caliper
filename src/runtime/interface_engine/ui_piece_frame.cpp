// Draw a private piece frame and restore its windows after an interrupted draw.
#include "runtime/interface_engine/ui_piece_frame.h"

#include "runtime/interface_engine/ui_context.h"
#include "runtime/interface_engine/ui_image_texture_pool.h"
#include "runtime/interface_engine/ui_imgui_internal.h"
#include "runtime/interface_engine/ui_input.h"
#include "runtime/interface_engine/ui_piece_body.h"
#include "runtime/interface_engine/ui_piece_context_scope.h"
#include "runtime/interface_engine/ui_replay.h"
#include "runtime/interface_engine/ui_snapshot_filter.h"
#include "runtime/interface_engine/ui_vm.h"
#include "runtime/ui/frame_textures.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"
#include "runtime/ui/ui_recovery.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <memory>
#include <utility>

namespace caliper_ui {
namespace {

void clear_draw_list_output(ImDrawList* dl) {
    if (!dl)
        return;
    if (dl->_Splitter._Count > 1)
        dl->_Splitter.Merge(dl);
    dl->IdxBuffer.Size = 0;
    dl->VtxBuffer.Size = 0;
    dl->_VtxCurrentIdx = 0;
    dl->_VtxWritePtr = dl->VtxBuffer.Data;
    dl->_IdxWritePtr = dl->IdxBuffer.Data;
    dl->_Path.Size = 0;
    dl->_CallbacksDataBuf.Size = 0;
    if (dl->CmdBuffer.Size > 0) {
        dl->CmdBuffer.Size = 1;
        dl->CmdBuffer[0].ElemCount = 0;
        dl->CmdBuffer[0].IdxOffset = 0;
        dl->CmdBuffer[0].VtxOffset = 0;
        dl->CmdBuffer[0].UserCallback = nullptr;
        dl->CmdBuffer[0].UserCallbackData = nullptr;
        dl->CmdBuffer[0].UserCallbackDataSize = 0;
        dl->CmdBuffer[0].UserCallbackDataOffset = -1;
        dl->_CmdHeader.VtxOffset = 0;
    }
}

void unwind_sub_children(ImGuiWindow* win, int prev_count) {
    if (!win)
        return;
    for (int i = prev_count; i < win->DC.ChildWindows.Size; ++i) {
        if (ImGuiWindow* sub = win->DC.ChildWindows[i]) {
            unwind_sub_children(sub, 0);
            clear_draw_list_output(sub->DrawList);
            sub->Active = false;
            sub->WriteAccessed = false;
            sub->LastFrameActive = -1;
            sub->BeginCount = 0;
        }
    }
    if (prev_count >= 0 && prev_count <= win->DC.ChildWindows.Size)
        win->DC.ChildWindows.Size = prev_count;
}

using PlotHistoryOwner = std::shared_ptr<UiPlotAppearanceHistory>;

void release_plot_history(ImGuiContext*, ImGuiContextHook* hook) {
    delete static_cast<PlotHistoryOwner*>(hook->UserData);
}

PlotHistoryOwner destination_plot_history(ImGuiContext& destination) {
    for (const ImGuiContextHook& hook : destination.Hooks)
        if (hook.Callback == release_plot_history)
            return *static_cast<PlotHistoryOwner*>(hook.UserData);

    auto* owner = new PlotHistoryOwner(std::make_shared<UiPlotAppearanceHistory>());
    ImGuiContextHook hook;
    hook.Type = ImGuiContextHookType_Shutdown;
    hook.Callback = release_plot_history;
    hook.UserData = owner;
    ImGui::AddContextHook(&destination, &hook);
    return *owner;
}

}  // namespace

UiPieceFrame::DrawListMark UiPieceFrame::mark_draw_list(ImDrawList* dl) {
    DrawListMark m;
    m.dl = dl;
    if (!dl)
        return m;
    m.cmd_size = dl->CmdBuffer.Size;
    m.idx_size = dl->IdxBuffer.Size;
    m.vtx_size = dl->VtxBuffer.Size;
    m.vtx_current_idx = dl->_VtxCurrentIdx;
    m.last_cmd_elem_count = (dl->CmdBuffer.Size > 0) ? dl->CmdBuffer.back().ElemCount : 0u;
    m.clip_stack_size = dl->_ClipRectStack.Size;
    m.tex_stack_size = dl->_TextureStack.Size;
    m.path_size = dl->_Path.Size;
    m.cb_data_size = dl->_CallbacksDataBuf.Size;
    m.cmd_header = dl->_CmdHeader;
    return m;
}

void UiPieceFrame::restore_draw_list(const DrawListMark& m) {
    ImDrawList* dl = m.dl;
    if (!dl)
        return;
    if (dl->_Splitter._Count > 1)
        dl->_Splitter.Merge(dl);
    if (m.cmd_size <= dl->CmdBuffer.Size)
        dl->CmdBuffer.Size = m.cmd_size;
    if (dl->CmdBuffer.Size > 0 && dl->CmdBuffer.Size == m.cmd_size)
        dl->CmdBuffer.back().ElemCount = m.last_cmd_elem_count;
    if (m.idx_size <= dl->IdxBuffer.Size)
        dl->IdxBuffer.Size = m.idx_size;
    if (m.vtx_size <= dl->VtxBuffer.Size)
        dl->VtxBuffer.Size = m.vtx_size;
    dl->_VtxCurrentIdx = m.vtx_current_idx;
    dl->_VtxWritePtr = dl->VtxBuffer.Data + dl->VtxBuffer.Size;
    dl->_IdxWritePtr = dl->IdxBuffer.Data + dl->IdxBuffer.Size;
    if (m.clip_stack_size <= dl->_ClipRectStack.Size)
        dl->_ClipRectStack.Size = m.clip_stack_size;
    if (m.tex_stack_size <= dl->_TextureStack.Size)
        dl->_TextureStack.Size = m.tex_stack_size;
    if (m.path_size <= dl->_Path.Size)
        dl->_Path.Size = m.path_size;
    if (m.cb_data_size <= dl->_CallbacksDataBuf.Size)
        dl->_CallbacksDataBuf.Size = m.cb_data_size;
    dl->_CmdHeader = m.cmd_header;
}

UiPieceFrame::SavedWindowLayout UiPieceFrame::save_window_layout(const ImGuiWindow* win) {
    SavedWindowLayout s;
    if (!win)
        return s;
    s.cursor_pos = win->DC.CursorPos;
    s.cursor_pos_prev_line = win->DC.CursorPosPrevLine;
    s.cursor_max_pos = win->DC.CursorMaxPos;
    s.ideal_max_pos = win->DC.IdealMaxPos;
    s.curr_line_size = win->DC.CurrLineSize;
    s.prev_line_size = win->DC.PrevLineSize;
    s.curr_line_text_base_offset = win->DC.CurrLineTextBaseOffset;
    s.prev_line_text_base_offset = win->DC.PrevLineTextBaseOffset;
    s.indent = win->DC.Indent;
    s.group_offset = win->DC.GroupOffset;
    s.is_same_line = win->DC.IsSameLine;
    s.is_set_pos = win->DC.IsSetPos;
    s.child_windows_size = win->DC.ChildWindows.Size;
    return s;
}

void UiPieceFrame::restore_window_layout(ImGuiWindow* win, const SavedWindowLayout& s) {
    if (!win)
        return;
    unwind_sub_children(win, s.child_windows_size);
    win->DC.CursorPos = s.cursor_pos;
    win->DC.CursorPosPrevLine = s.cursor_pos_prev_line;
    win->DC.CursorMaxPos = s.cursor_max_pos;
    win->DC.IdealMaxPos = s.ideal_max_pos;
    win->DC.CurrLineSize = s.curr_line_size;
    win->DC.PrevLineSize = s.prev_line_size;
    win->DC.CurrLineTextBaseOffset = s.curr_line_text_base_offset;
    win->DC.PrevLineTextBaseOffset = s.prev_line_text_base_offset;
    win->DC.Indent = s.indent;
    win->DC.GroupOffset = s.group_offset;
    win->DC.IsSameLine = s.is_same_line;
    win->DC.IsSetPos = s.is_set_pos;
}

void UiPieceFrame::start_sources(const UiFrameInput& original, std::optional<std::int64_t> step, UiSceneProvider* provider,
                                 const std::shared_ptr<const UiSceneProvider::SourceSnapshot>& shown) {
    source_step = step;
    bound_sources = original.bound_sources;
    if (!provider) return;
    auto sources = provider->panel_sources(original.panel_id);
    if (shown) {
        const auto borrowed = provider->current_sources(shown);
        sources.insert(sources.end(), borrowed.begin(), borrowed.end());
    }
    has_external_sources = !sources.empty();
    bound_sources.insert(bound_sources.end(), sources.begin(), sources.end());
}

void UiPieceFrame::add_sources(const std::vector<caliper::BoundSource>& sources) {
    bound_sources.insert(bound_sources.end(), sources.begin(), sources.end());
}

caliper::SourceGate UiPieceFrame::check_sources() const {
    // A displayed snapshot is complete at its own step, also when the cursor is now before it.
    return caliper::source_gate(bound_sources, waiting_gate ? std::nullopt : source_step);
}

void UiPieceFrame::set_input(const UiFrameInput& original, ImVec2 size, bool browser) {
    input = original;
    if (browser) display_states = original.states;
    if (input->width <= 0.0f) input->width = size.x;
    if (input->height <= 0.0f) input->height = size.y;
}

void UiPieceFrame::use_shown_sources(const caliper::SourceGate& gate, const UiFrameInput& shown) {
    waiting_gate = gate;
    keep_shown_sources(*input, shown);
    bound_sources = input->bound_sources;
}

void UiPieceFrame::prepare_script(const nlohmann::json& writes, const caliper::SourceGate& gate, const UiFrameInput& source_input) {
    if (!writes.empty()) {
        for (const auto& [id, value] : writes.items())
            input->states[id] = value;
    }
    if (gate.step) input->step = gate.step;
    source_read = source_input.source_read;
    input->source_read = [this](std::string_view slot) {
        if (source_read) source_read(slot);
        const std::string key(slot);
        UiRawSource raw;
        bool has_raw = input->source_resolver && input->source_resolver(slot, &raw);
        if (!has_raw) {
            if (const auto it = input->raw_sources.find(key); it != input->raw_sources.end()) {
                raw = it->second;
                has_raw = true;
            }
        }
        if (has_raw) {
            retainable &= bool(raw.owner);
            if (raw.owner) retained_sources[key] = raw;
        }
        for (const auto& source : bound_sources) if (source.slot == slot) return;
        caliper::BoundSource source{key, key, caliper::SourceState::ready, {}};
        if (const auto it = input->resources.find(key); it != input->resources.end()) {
            source.step = it->second.step;
        } else if (has_raw) source.step = raw.step;
        bound_sources.push_back(std::move(source));
    };
}

void UiPieceFrame::record_usage(UiFrameResult& res_out) {
    for (const auto& [key, value] : res_out.guard_usage) {
        auto& peak = attempt_usage[key];
        if (value.used >= peak.used)
            peak = value;
    }
    res_out.guard_usage = attempt_usage;
}

void UiPieceFrame::suspend(double elapsed_ms, bool retried_after_gc) {
    active_ms = elapsed_ms;
    retried = retried_after_gc;
    scene_open = caliper_host::UiCheckpoint::in_scene();
}

void UiPieceFrame::check_retention(bool has_snapshot) {
    retainable &= !has_external_sources || has_snapshot;
}

std::shared_ptr<UiFrameInput> UiPieceFrame::retain_input() {
    if (!retainable || bound_sources.empty()) return {};
    auto retained = std::make_shared<UiFrameInput>(*input);
    retained->bound_sources = bound_sources;
    retained->raw_sources = std::move(retained_sources);
    retained->source_resolver = {};
    retained->source_read = {};
    return retained;
}

std::vector<UiWidgetRect> UiPieceFrame::take_widgets() {
    return widgets.take();
}

void UiPieceFrame::retain_raw_sources() {
    auto resolve = [&](const std::string& slot) {
        UiRawSource raw;
        if (!input->raw_sources.count(slot) && input->source_resolver(slot, &raw))
            input->raw_sources.emplace(slot, std::move(raw));
    };
    if (input->source_resolver) {
        for (const auto& source : bound_sources) resolve(source.slot);
        for (const auto& entry : input->slot_to_source) resolve(entry.first);
        for (const auto& entry : input->resources) resolve(entry.first);
        input->source_resolver = {};
    }
    source_read = {};
    for (auto& [slot, raw] : input->raw_sources) {
        if (raw.owner) continue;
        if (raw.table_rows) {
            auto rows = std::make_shared<nlohmann::json>(*raw.table_rows);
            raw.table_rows = rows.get();
            raw.owner = std::move(rows);
        } else if (raw.data) {
            auto bytes = std::make_shared<std::vector<std::uint8_t>>(raw.data, raw.data + raw.byte_len);
            raw.data = bytes->data();
            raw.owner = std::move(bytes);
        }
    }
}

void UiPieceFrame::select(PieceContext& context) {
    context.select();
    if (scene_open)
        caliper_host::UiCheckpoint::set_active_scene(true, &ImGuiUiBackend::abort_from_checkpoint, backend.get());
}

void UiPieceFrame::begin(Host host, const UiPieceContextScope& parent, const ImGuiViewport& viewport,
                         const ImRect& body_clip, const UiLookColors& look, ImVec2 size, bool stock_plot_selection,
                         const ImRect& content, ImGuiID body) {
    content_min = content.Min;
    content_max = content.Max;
    body_id = body;
    auto& context = host.context;
    auto& router = host.input;
    host.image_pool.begin_frame();
    if (host.scene_provider) {
        host.scene_provider->begin_panel_frame();
        if (waiting_gate) host.scene_provider->use_source_snapshot(host.shown_scene_sources);
    }
    piece_look = look;
    piece_look.ui_font = context.fonts.remap(look.ui_font);
    piece_look.mono_font = context.fonts.remap(look.mono_font);
    table_font = context.fonts.remap(sternbild::fonts().ui);
    router.begin(*parent.imgui, *context.imgui);
    if (stock_plot_selection) {
        // The router has observed the current clipped body and collected this frame's input.
        auto& display = *parent.imgui;
        const auto& io = display.IO;
        const bool popup_press = UiPieceInput::popup_owns_pointer(display);
        const bool owns_left = !popup_press && router.owns_body_button(display, ImGuiMouseButton_Left);
        const bool hovered = !popup_press && router.body_hovered(display);
        const bool clicked = owns_left && io.MouseClicked[ImGuiMouseButton_Left];
        // Stock selection disables ImPlot input and owns its left drag explicitly.
        if (io.KeyShift && hovered && clicked)
            router.capture_body_button(display, ImGuiMouseButton_Left);
        auto& props = input->props;
        props["shift_down"] = io.KeyShift;
        props["hover_content"] = hovered;
        props["mouse_left_clicked"] = clicked;
        props["mouse_left_down"] = owns_left && io.MouseDown[ImGuiMouseButton_Left];
    }
    context.imgui->IO.DisplaySize = viewport.Size;
    if (viewport.FramebufferScale.x > 0.0f && viewport.FramebufferScale.y > 0.0f)
        context.imgui->IO.DisplayFramebufferScale = viewport.FramebufferScale;
    plot_history = destination_plot_history(*parent.imgui);
    context.select();
    context.bind_plot_history(plot_history, body_id);
    ImGui::NewFrame();

    ImGui::SetNextWindowPos(viewport.Pos);
    ImGui::SetNextWindowSize(viewport.Size);
    ImGui::Begin("##ui_piece_surface", nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoBringToFrontOnFocus |
        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoScrollWithMouse |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoMouseInputs);
    ImGui::PushClipRect(body_clip.Min, body_clip.Max, true);
    ImGui::SetCursorScreenPos(content_min);
    if (input->control_chrome) {
        if (piece_look.ui_font) {
            const float sz = piece_look.ui_size > 0.0f ? piece_look.ui_size : ImGui::GetFontSize();
            ImGui::PushFont(piece_look.ui_font, sz);
            control_font_pushed = true;
        }
        auto push_col = [&](ImGuiCol idx, ImU32 fallback, ImU32 custom) {
            ImGui::PushStyleColor(idx, custom ? custom : fallback);
            ++control_colors_pushed;
        };
        push_col(ImGuiCol_Text, sternbild::col::parchment, piece_look.text);
        push_col(ImGuiCol_TextDisabled, sternbild::col::faint, piece_look.faint);
        push_col(ImGuiCol_FrameBg, sternbild::col::plate, piece_look.plate);
        push_col(ImGuiCol_FrameBgHovered, sternbild::col::plate_hover, piece_look.plate_hover);
        push_col(ImGuiCol_FrameBgActive, sternbild::col::plate_hover, piece_look.plate_hover);
        push_col(ImGuiCol_SliderGrab, sternbild::col::bronze, piece_look.accent);
        push_col(ImGuiCol_SliderGrabActive, sternbild::col::parchment, piece_look.line);
        push_col(ImGuiCol_Button, sternbild::col::plate, piece_look.plate);
        push_col(ImGuiCol_ButtonHovered, sternbild::col::plate_hover, piece_look.plate_hover);
        push_col(ImGuiCol_ButtonActive, sternbild::col::rule, piece_look.rule);
        push_col(ImGuiCol_Border, sternbild::col::rule_faint, piece_look.rule_faint);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        ++control_vars_pushed;
    }

    ImGui::PushID(host.program_id.c_str());
    begin_piece_body(size, input->flush_padding, false);
    child_win = ImGui::GetCurrentWindow();
    router.prepare_body(*context.imgui, *child_win);
    child_dl_mark = mark_draw_list(child_win->DrawList);
    saved_layout = save_window_layout(child_win);
    inner_cp = caliper_host::UiCheckpoint::store();
    auto& piece_context = *context.imgui;
    open_popups = piece_context.OpenPopupStack;
    tooltip_count = piece_context.TooltipOverrideCount;
    previous_tooltip = piece_context.TooltipPreviousWindow;
    nav_window = piece_context.NavWindow;
    for (auto* window : piece_context.Windows) {
        if (window->Flags & overlay_flags) {
            overlays.push_back({window, window->LastFrameActive, window->HiddenFramesCanSkipItems,
                                window->HiddenFramesCannotSkipItems, window->HiddenFramesForRenderOnly,
                                window->Hidden});
        }
    }
    dismissal = router.dismissal();
}

void UiPieceFrame::make_backend(Host host) {
    backend = std::make_unique<ImGuiUiBackend>(
        piece_look,
        content_min,
        content_max,
        widgets.writer(),
        input->panel_id,
        host.scene_provider,
        &host.image_pool,
        /*include_overlays=*/true);
    backend->defer_key_mask_commit();
    backend->set_control_chrome(input->control_chrome);
    backend->set_plot_appearance_history(*plot_history, body_id);
    if (input->plot_overlay_hook)
        backend->set_plot_overlay_hook(&input->plot_overlay_hook);
    if (input->scene_delegate_hook)
        backend->set_scene_delegate_hook(&input->scene_delegate_hook);
    backend->bind_piece_controls(host.context.plots3d, host.context.slider_edits);
    host.context.slider_edits.next_frame(input->page_cursor ? ui_page_step(*input) : std::nullopt);
    backend->set_table_font(table_font ? table_font : ImGui::GetFont());
    if (host.scene_provider) {
        const auto heap = host.vm->current_memory_bytes() + host.scene_provider->key_mask_memory();
        const auto limit = host.limits.max_memory_bytes;
        host.scene_provider->set_source_texture_budget(limit - std::min<std::uint64_t>(heap, limit));
    }
    // A retry gets a new backend. A resumed draw keeps its original vertex spans.
    backend->start_body(*child_win);
}

void UiPieceFrame::unwind(UiImageTexturePool* restart, bool keep_popup_dismissal) {
    auto& piece_context = *child_win->Ctx;
    const auto& current_popups = piece_context.OpenPopupStack;
    const bool popup_closed = keep_popup_dismissal && !open_popups.empty() &&
        (current_popups.empty() || current_popups.front().PopupId != open_popups.front().PopupId ||
         current_popups.front().OpenFrameCount != open_popups.front().OpenFrameCount);
    backend->scene_abort();
    backend->canvas_unwind();
    backend->plot_finish();
    inner_cp.recover();
    restore_draw_list(child_dl_mark);
    // The private frame starts with no active overlay windows. Tooltips
    // are independent windows and do not appear in OpenPopupStack.
    for (auto* window : piece_context.Windows) {
        if (!window->Active || !(window->Flags & overlay_flags))
            continue;
        unwind_sub_children(window, 0);
        clear_draw_list_output(window->DrawList);
        window->Active = false;
        window->WriteAccessed = false;
        window->LastFrameActive = -1;
        window->BeginCount = 0;
    }
    restore_window_layout(child_win, saved_layout);
    for (const auto& overlay : overlays) {
        auto& window = *overlay.window;
        window.LastFrameActive = overlay.last_frame_active;
        window.HiddenFramesCanSkipItems = overlay.hidden_skip;
        window.HiddenFramesCannotSkipItems = overlay.hidden_measure;
        window.HiddenFramesForRenderOnly = overlay.hidden_render;
        window.Hidden = overlay.hidden;
    }
    piece_context.OpenPopupStack = open_popups;
    piece_context.TooltipOverrideCount = tooltip_count;
    piece_context.TooltipPreviousWindow = previous_tooltip;
    if (piece_context.NavWindow && !piece_context.NavWindow->Active && piece_context.NavWindow != nav_window)
        ImGui::FocusWindow(nav_window);
    if (popup_closed)
        UiPieceInput::close_popups(piece_context);
    widgets.clear();
    if (restart) restart->begin_frame();
    backend.reset();
}

bool UiPieceFrame::finish(ImGuiContext* destination, UiPieceReplay* frame) {
    UiPieceBody content;
    if (frame) {
        content = backend->finish_body();
        backend.reset();
    }
    if (child_win->DC.IsSetPos) {
        ImGui::SetCursorScreenPos(content_min);
        ImGui::Dummy(ImVec2(0.0f, 0.0f));
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopID();
    if (control_vars_pushed > 0)
        ImGui::PopStyleVar(control_vars_pushed);
    if (control_colors_pushed > 0)
        ImGui::PopStyleColor(control_colors_pushed);
    if (control_font_pushed)
        ImGui::PopFont();
    ImGui::PopClipRect();
    ImGui::End();
    if (frame) {
        ImGui::Render();
        frame->capture(child_win, content_min, destination, frame_textures());
        return frame->cacheable() && content.visible(*ImGui::GetDrawData());
    }
    ImGui::EndFrame();
    return false;
}

}  // namespace caliper_ui
