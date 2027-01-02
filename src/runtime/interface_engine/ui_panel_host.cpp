// Route a panel draw to its status view, live worker or private piece context.
#include "runtime/interface_engine/ui_panel_host.h"

#include "core/command_keys.gen.h"
#include "core/source_gate.h"
#include "protocol/base/load_log.h"
#include "protocol/caliper_codes.gen.h"
#include "runtime/interface_engine/platform/schedule.h"
#include "runtime/interface_engine/ui_browser_panel_control.h"
#include "runtime/interface_engine/ui_clock.h"
#include "runtime/interface_engine/ui_context.h"
#include "runtime/interface_engine/ui_foreign_review_card.h"
#include "runtime/interface_engine/ui_image_texture_pool.h"
#include "runtime/interface_engine/ui_imgui_internal.h"
#include "runtime/interface_engine/ui_input.h"
#include "runtime/interface_engine/ui_live.h"
#include "runtime/interface_engine/ui_panel_publication.h"
#include "runtime/interface_engine/ui_panel_status.h"
#include "runtime/interface_engine/ui_piece_context_scope.h"
#include "runtime/interface_engine/ui_piece_frame.h"
#include "runtime/interface_engine/ui_render_owner.h"
#include "runtime/interface_engine/ui_replay.h"
#include "runtime/interface_engine/ui_snapshot_filter.h"
#include "runtime/interface_engine/ui_vm.h"
#include "runtime/loading/view_loading.h"
#include "runtime/ui/control_press.h"
#include "runtime/ui/ui_recovery.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace caliper_ui {

namespace cmd = caliper_builder::cmd;
namespace {

bool limits_equal(const UiFrameLimits& a, const UiFrameLimits& b) {
    return a.max_source_bytes == b.max_source_bytes &&
           a.max_memory_bytes == b.max_memory_bytes &&
           a.max_frame_host_bytes == b.max_frame_host_bytes &&
           a.quality_frame_ms == b.quality_frame_ms &&
           a.max_commands == b.max_commands &&
           a.max_cmd_array_values == b.max_cmd_array_values &&
           a.max_cmd_buffer_bytes == b.max_cmd_buffer_bytes &&
           a.max_tensor_values == b.max_tensor_values &&
           a.max_table_rows == b.max_table_rows &&
           a.max_resource_elements == b.max_resource_elements &&
           a.max_scene_views == b.max_scene_views &&
           a.max_anim_channels == b.max_anim_channels &&
           a.max_area_depth == b.max_area_depth &&
           a.max_source_texture_side == b.max_source_texture_side &&
           a.max_source_texture_texels == b.max_source_texture_texels &&
           a.max_source_scene_points == b.max_source_scene_points;
}

}  // namespace

struct UiPanelHost::Impl {
    std::optional<PieceContext> context{std::in_place};
    UiPieceInput input;
    std::unique_ptr<UiVm> vm;
    std::unique_ptr<UiLivePanel> live;
    struct Browser {
        bool load = false;
        bool stopped = false;
        std::unique_ptr<UiPieceFrame> paused;
        double started_ms = 0;
        double previous_tick = -1;
        double cadence_ms = caliper_ui::limits::kQualityFrameMs;
        UiBrowserPanelControl panel_control;

        double deadline();
        void control(ImVec2 min, ImVec2 max, const UiLookColors& look, UiPanelDrawOutput& out);
    };
    std::unique_ptr<Browser> browser;
    void discard_browser_work();
    UiImageTexturePool image_pool;
    UiPanelPublication publication;
    std::string program_id;
    std::string piece_hash;
    std::string source;
    UiFrameLimits limits;
    UiSceneProvider* scene_provider = nullptr;
    bool has_piece = false;
    bool refused = false;
    UiDiagnostic refusal;
    std::optional<UiForeignReviewInfo> foreign_review;

    UiPieceFrame::Host frame_host() {
        return {*context, input, image_pool, scene_provider, publication.scene_sources(), publication.stages(),
                program_id, vm.get(), limits};
    }
};

double UiPanelHost::Impl::Browser::deadline() {
    const double tick = frame_tick_ms();
    // A missed refresh must not inflate the next slice, especially on return
    // from a hidden tab. Start with the existing frame reference.
    if (previous_tick >= 0 && tick > previous_tick)
        cadence_ms = std::min(cadence_ms, tick - previous_tick);
    previous_tick = tick;
    return tick + cadence_ms;
}

void UiPanelHost::Impl::Browser::control(ImVec2 min, ImVec2 max, const UiLookColors& look, UiPanelDrawOutput& out) {
    out.running = out.held_mark = !stopped;
    out.stopped = stopped;
    if (!stopped) out.elapsed_ms = caliper_ui::elapsed_ms() - started_ms;
    out.widgets.push_back(panel_control.draw(min, max, look, stopped, out.elapsed_ms));
}

void UiPanelHost::Impl::discard_browser_work() {
    if (!browser) return;
    input.reset();
    if (auto frame = std::move(browser->paused)) {
        UiPieceContextScope parent;
        UiPieceRenderOwner owner(parent.imgui, frame->render_frame_id());
        caliper_host::UiCheckpoint::SceneScope scene;
        frame->select(*context);
        frame->draw_backend()->set_key_space_view(nullptr);
        frame->draw_backend()->finish_key_mask_frame(false);
        frame->unwind(nullptr);
        frame->finish(parent.imgui);
        parent.restore();
        image_pool.end_frame(true, false);
    }
    vm.reset();
    context.emplace();
    publication.discard_browser_work(image_pool);
    if (scene_provider) scene_provider->retire_piece();
    browser->panel_control.invalidate();
    browser->load = false;
    browser->stopped = false;
}

void UiPanelHost::select_piece_context() const {
    impl_->context->select();
}

UiPanelHost::UiPanelHost(Mode mode) : impl_(std::make_unique<Impl>()) {
    if (mode == Mode::Live) {
        impl_->live = make_live_worker(impl_->input);
        if (impl_->live) return;
        impl_->browser = std::make_unique<Impl::Browser>();
    }
    impl_->vm = std::make_unique<UiVm>();
}
UiPanelHost::~UiPanelHost() {
    impl_->discard_browser_work();
}

void UiPanelHost::set_scene_provider(UiSceneProvider* provider) {
    if (impl_->scene_provider != provider) {
        if (impl_->live) {
            const bool replace = impl_->scene_provider && impl_->has_piece && !impl_->live->stopped;
            impl_->live->set_provider(provider);
            if (replace) impl_->live->load(impl_->program_id, impl_->source, impl_->limits);
        } else
        {
            impl_->publication.discard_pending(impl_->image_pool, impl_->browser != nullptr);
        }
    }
    impl_->scene_provider = provider;
}

void UiPanelHost::set_piece(
    std::string program_id,
    std::string piece_hash,
    std::string source,
    const UiFrameLimits& lim) {
    if (impl_->has_piece && !impl_->refused && !impl_->foreign_review.has_value() &&
        impl_->program_id == program_id &&
        impl_->piece_hash == piece_hash &&
        impl_->source == source &&
        limits_equal(impl_->limits, lim)) {
        return;
    }

    if (impl_->browser) {
        impl_->discard_browser_work();
        impl_->vm = std::make_unique<UiVm>();
        impl_->browser->load = true;
    }
    impl_->program_id = std::move(program_id);
    impl_->piece_hash = std::move(piece_hash);
    impl_->source = std::move(source);
    impl_->limits = lim;
    impl_->has_piece = true;
    impl_->refused = false;
    impl_->refusal = UiDiagnostic{};
    impl_->foreign_review.reset();
    impl_->publication.set_frame_count(0);
    impl_->input.reset();
    impl_->publication.replace_piece(impl_->image_pool, impl_->browser != nullptr);
    if (impl_->live) {
        impl_->live->load(impl_->program_id, impl_->source, impl_->limits);
        return;
    }
    if (impl_->browser) return;
    impl_->vm->load(impl_->source, impl_->limits, impl_->program_id);
}

void UiPanelHost::set_refused(std::string program_id, UiDiagnostic refusal) {
    if (impl_->live) impl_->live->clear();
    if (impl_->browser) {
        impl_->discard_browser_work();
        impl_->vm = std::make_unique<UiVm>();
    }
    impl_->program_id = std::move(program_id);
    impl_->has_piece = false;
    impl_->refused = true;
    impl_->foreign_review.reset();
    impl_->input.reset();
    impl_->publication.replace_piece(impl_->image_pool, impl_->browser != nullptr);
    impl_->refusal = std::move(refusal);
    if (impl_->refusal.code.empty())
        impl_->refusal.code = caliper_codes::kProgramUiError;
}

void UiPanelHost::set_foreign_review(UiForeignReviewInfo info) {
    if (impl_->live) impl_->live->clear();
    if (impl_->browser) {
        impl_->discard_browser_work();
        impl_->vm = std::make_unique<UiVm>();
    }
    impl_->program_id = info.program_id;
    impl_->has_piece = false;
    impl_->refused = true;
    impl_->input.reset();
    impl_->publication.replace_piece(impl_->image_pool, impl_->browser != nullptr);
    impl_->refusal = UiDiagnostic{};
    impl_->refusal.code = caliper_codes::kProgramNeedsReview;
    impl_->refusal.message = info.piece_pin.empty()
        ? std::string("Foreign UI piece requires review before execution.")
        : ("Foreign piece " + info.piece_pin + " requires review before execution.");
    impl_->foreign_review = std::move(info);
}

bool UiPanelHost::has_ready_live_frame() const {
    return impl_->live && impl_->has_piece && !impl_->refused && !impl_->foreign_review.has_value() &&
        impl_->live->ready_to_publish();
}

bool UiPanelHost::kick_live(
    ImVec2 content_min,
    ImVec2 content_max,
    const UiFrameInput& input,
    const UiLookColors& look) {
    if (!impl_->live || !impl_->has_piece || impl_->refused || impl_->foreign_review.has_value())
        return false;
    return impl_->live->kick(content_min, content_max, input, look);
}

UiPanelDrawOutput UiPanelHost::draw(
    ImVec2 content_min,
    ImVec2 content_max,
    const UiFrameInput& input,
    const UiLookColors& look,
    bool stock_plot_selection,
    UiLiveFrameBudget* display_budget) {
    (void)display_budget;
    UiPanelDrawOutput out;
    auto& publication = impl_->publication;
    out.frames = publication.frame_count();

    auto* browser = impl_->browser.get();
    const bool viewer = browser && input.viewer_only;
    if (browser && (content_max.x <= content_min.x || content_max.y <= content_min.y)) {
        // A hidden canvas has no display frame. Keep the private frame open,
        // but retire its input and prevent a late popup from reopening.
        impl_->input.release();
        publication.dismiss_overlays();
        browser->panel_control.invalidate();
        return out;
    }
    if (impl_->foreign_review.has_value()) {
        auto [clicked, widgets] = draw_ui_foreign_review_card(
            content_min, content_max, *impl_->foreign_review, look, input.panel_id);
        out.widgets = std::move(widgets);
        out.error = impl_->refusal;
        out.error_card = true;
        out.foreign_approved = clicked;
        return out;
    }

    if (impl_->refused) {
        draw_ui_error_card(content_min, content_max, impl_->refusal, look);
        out.error = impl_->refusal;
        out.error_card = true;
        return out;
    }

    if (impl_->live) {
        control_press();
        out = impl_->live->draw(content_min, content_max, input, look, display_budget);
        publication.set_frame_count(out.frames);
        control_press(input.panel_id);
        return out;
    }
    if (browser && impl_->has_piece) {
        control_press();
        const double deadline = browser->deadline();
        const double late_slice = input.browser_panels > 0 ? browser->cadence_ms / double(input.browser_panels) : 0;
        impl_->vm->slice_until(deadline, late_slice);
        if (!impl_->vm->suspended()) browser->started_ms = caliper_ui::elapsed_ms();
        if (browser->load) {
            browser->load = false;
            impl_->vm->load(impl_->source, impl_->limits, impl_->program_id);
        } else if (!impl_->vm->ready() && impl_->vm->suspended()) {
            impl_->vm->resume_module();
        }
    }
    const bool ready = impl_->vm->ready();
    const bool waiting = browser && (browser->stopped || (!ready && impl_->vm->suspended()));
    if (!ready && !waiting) {
        UiDiagnostic diag = impl_->vm->diagnostic();
        if (diag.ok()) {
            diag.code = caliper_codes::kProgramUiError;
            diag.message = "UI piece is not loaded.";
        }
        draw_ui_error_card(content_min, content_max, diag, look);
        out.error = std::move(diag);
        out.error_card = true;
        out.memory_bytes = impl_->vm->current_memory_bytes();
        return out;
    }

    const ImVec2 size(
        std::max(1.0f, content_max.x - content_min.x),
        std::max(1.0f, content_max.y - content_min.y));

    const auto draw_t0 = caliper_ui::UiClock::now();
    ImGui::SetCursorScreenPos(content_min);

    UiPieceContextScope parent;
    UiPieceRenderOwner render_owner(parent.imgui, browser && browser->paused ? browser->paused->render_frame_id() : -1);
    impl_->image_pool.prepare(parent.imgui);
    publication.prepare_destination(parent.imgui, impl_->image_pool);
    const ImGuiViewport& viewport = *ImGui::GetWindowViewport();
    const ImRect surface_clip(viewport.Pos, ImVec2(viewport.Pos.x + viewport.Size.x,
                                                  viewport.Pos.y + viewport.Size.y));
    ImGui::PushID(impl_->program_id.c_str());
    begin_piece_body(size, input.flush_padding, true);
    ImGuiWindow* const host_child = ImGui::GetCurrentWindow();
    ImDrawList* const host_dl = host_child->DrawList;
    const ImRect body_clip = host_child->OuterRectClipped;
    if (!browser || !browser->stopped)
        impl_->input.observe(*parent.imgui, *host_child, content_min);

    auto finish_child_scope = [&] {
        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::PopID();
    };
    const UiPanelPublication::Display display{
        impl_->frame_host(), parent, browser != nullptr, [](const UiVm& vm) { return vm.suspended(); },
        host_child, content_min, body_clip, surface_clip};

    if (browser && !browser->stopped) {
        std::vector<UiPieceInput::HitRect> hits;
        const auto popup = publication.project_popup(display, hits);
        impl_->input.update_popup_hits(hits, popup);
        const auto before = impl_->input.dismissal();
        const bool hidden = host_child->Hidden || body_clip.GetWidth() <= 0 || body_clip.GetHeight() <= 0;
        impl_->input.collect_live(*parent.imgui, hidden || popup == UiPiecePopup::Clipped);
        if (before != impl_->input.dismissal()) {
            publication.dismiss_overlays();
        }
    }
    auto present_browser_hold = [&] {
        out.shown_step = publication.step();
        if (publication.has_frame()) {
            out.kept_last_good_frame = browser->stopped
                ? publication.replay_stopped(display)
                : publication.present(display);
        }
        finish_child_scope();
        if (!input.held_mark_in_chrome) {
            browser->control(content_min, content_max, look, out);
            control_press(input.panel_id);
            return;
        }
        auto bounds = body_clip;
        const auto& panel = *ImGui::GetCurrentWindow();
        if (content_min.y - panel.Pos.y >= ImGui::GetFrameHeight()) {
            ImRect strip(panel.Pos, ImVec2(panel.Pos.x + panel.Size.x, content_min.y));
            strip.ClipWith(panel.OuterRectClipped);
            if (strip.GetHeight() >= ImGui::GetFrameHeight()) bounds = strip;
        }
        if (!host_child->Hidden && bounds.GetWidth() > 0.0f && bounds.GetHeight() > 0.0f)
            browser->control(bounds.Min, bounds.Max, look, out);
        else {
            browser->panel_control.invalidate();
            out.running = out.held_mark = !browser->stopped;
            out.stopped = browser->stopped;
        }
        control_press(input.panel_id);
    };
    if (waiting) {
        present_browser_hold();
        return out;
    }
    const bool resuming = browser && browser->paused;
    // A suspended frame moves between ticks. Synchronous calls own their frame on the stack.
    std::optional<UiPieceFrame> local;
    auto work = resuming ? std::move(browser->paused) :
                browser ? std::make_unique<UiPieceFrame>() : nullptr;
    auto& frame = work ? *work : local.emplace();
    const auto current_snapshot = make_dispatch_snapshot(input);
    const auto source_step = ui_cursor_step(input);
    if (!resuming)
        frame.start_sources(input, source_step, impl_->scene_provider, publication.scene_sources());
    const auto& stages = publication.stages();
    if (!resuming && stages.live_sources && !uses_stored_inputs(stages, current_snapshot))
        publication.clear_scan();
    auto check_sources = [&] {
        caliper_load::Span span{"gate.decision", input.panel_id};
        return stages.stage_gate(frame.check_sources());
    };
    out.source_gate = check_sources();
    // The stored gate is always complete, thus only the window gate shows that a source left.
    if (!resuming && stages.live_sources && !out.source_gate.unavailable) out.source_gate = stages.live_sources->stored;
    out.shown_step = publication.step();
    auto mark_other_step = [&](const caliper::SourceGate& gate, std::optional<std::int64_t> drawn_step) {
        mark_ui_other_step(out, input, gate, drawn_step, {content_min, content_max}, body_clip, look, host_dl);
    };
    auto hold_frame = [&](const caliper::LoadStage* scan = nullptr) {
        publication.hold_frame(display, out);
        if (out.kept_last_good_frame) {
            if (scan) {
                out.held_mark = true;
                out.held_stage = *scan;
                host_dl->PushClipRect(body_clip.Min, body_clip.Max, false);
                draw_ui_recompute_bar(content_min, content_max, *scan, look, host_dl);
                if (!input.held_mark_in_chrome && publication.step())
                    draw_ui_held_mark(content_min, content_max, *publication.step(), out.held_stage, look, host_dl);
                host_dl->PopClipRect();
            } else {
                mark_other_step(out.source_gate, publication.cursor_step());
            }
        }
        finish_child_scope();
        if (scan || !out.kept_last_good_frame)
            draw_ui_loading_state(content_min, content_max, out.source_gate, look, scan, out.kept_last_good_frame);
        else
            caliper_host::ViewLoading::observe(out.source_gate, true);
    };
    // A candidate owns its textures until the uploads complete. No script runs while it waits. A newer snapshot
    // waits too: each complete snapshot is shown in its order, and the input that the candidate read takes effect.
    const bool upload_pending = publication.check_pending(display, out.source_gate, current_snapshot.run);
    const bool source_wait = publication.waiting_for_sources(out.source_gate, frame);
    if (!resuming && (upload_pending || source_wait)) {
        // Route dismissal against the visible frame before replay or promotion.
        if (impl_->context->imgui) {
            std::vector<UiPieceInput::HitRect> popup_rects;
            const auto popup = out.source_gate.unavailable || host_child->Hidden
                ? UiPiecePopup::None : publication.project_popup(display, popup_rects);
            impl_->input.update_popup_hits(popup_rects, popup);
            impl_->input.dismiss_popups(*parent.imgui, *impl_->context->imgui);
        }
        else if (browser) {
            impl_->input.release();
        }
        if (upload_pending && publication.uploads_ready(impl_->image_pool)) {
            const auto [current_gate, filter, commit_masks] = publication.promote(display, input, viewer, out);
            // The cursor or its snapshot can move on while the frame waits.
            mark_other_step(current_gate, publication.cursor_step());
            finish_child_scope();
            out.frames = publication.advance();
            out.published = browser != nullptr;
            if (browser && impl_->scene_provider) {
                if (!commit_masks) impl_->scene_provider->skip_key_mask_merge({""});
                impl_->scene_provider->skip_key_mask_merge(filter.skipped_mask_spaces);
            }
            if (browser && filter.dropped_effects) {
                out.hover_pick.reset();
                out.hover_writes.clear();
            }
        } else {
            hold_frame();
        }
        return out;
    }
    caliper_host::UiCheckpoint::SceneScope scene_scope;
    if (resuming) {
        frame.select(*impl_->context);
    } else
    {
        frame.set_input(input, size, browser != nullptr);
        const UiFrameInput* source_input = &input;
        if (!out.source_gate.complete()) {
            source_input = publication.retained_input();
            frame.use_shown_sources(out.source_gate, *source_input);
            out.source_gate = check_sources();
        }
        publication.prepare_script(frame, current_snapshot, out.source_gate, *source_input);
        if (stages.live_sources) frame.use_scan_sources(stages);
        impl_->context->create();
        impl_->context->prepare(parent);
        if (!impl_->context->fonts.prepare(*parent.imgui, *impl_->context->imgui)) {
            impl_->input.release();
            publication.clear_shown();
            finish_child_scope();
            out.error.code = caliper_codes::kProgramUiError;
            out.error.message = "The piece could not load the panel fonts.";
            out.error_card = true;
            draw_ui_error_card(content_min, content_max, out.error, look);
            return out;
        }
        frame.begin(impl_->frame_host(), parent, viewport, body_clip, look, size, stock_plot_selection,
                    ImRect(content_min, content_max), host_child->ID);
        if (browser)
            impl_->context->slider_edits.live = impl_->input.sliders.dispatch(content_min, frame.script_input().cursor.step);
    }
    const auto* active_input = &frame.script_input();
    auto unwind_attempt = [&](bool keep_popup_dismissal = false) {
        frame.unwind(&impl_->image_pool, keep_popup_dismissal);
    };
    // A newly built caller input can change while the private frame is held.
    const auto dispatch_snapshot = make_dispatch_snapshot(*active_input,
        browser ? frame.initial_states() : input.states);
    auto finish_piece_frame = [&](UiPieceReplay* replay = nullptr) {
        const bool visible = frame.finish(parent.imgui, replay);
        if (!replay) impl_->context->slider_edits.discard(impl_->input.sliders);
        parent.restore();
        impl_->input.finish(*parent.imgui, *impl_->context->imgui, false);
        return visible;
    };
    auto run_attempt = [&](UiFrameResult& res_out) {
        if (!frame.draw_backend())
            frame.make_backend(impl_->frame_host());
        ControlPress::Context context(parent.imgui);
        res_out = impl_->vm->frame(*active_input, *frame.draw_backend());
        if (impl_->vm->suspended()) return;
        if (impl_->scene_provider) {
            const auto total_bytes = res_out.memory_bytes +
                impl_->scene_provider->source_texture_memory(active_input->panel_id) +
                impl_->scene_provider->key_mask_memory();
            auto& memory_usage = res_out.guard_usage[cmd::GuardUsage::kMemoryBytes];
            memory_usage.used = std::max<std::uint64_t>(memory_usage.used, total_bytes);
            memory_usage.limit = impl_->limits.max_memory_bytes;
            memory_usage.ratio = memory_usage.limit ? double(memory_usage.used) / double(memory_usage.limit) : 0.0;
            if (res_out.ok() && (total_bytes > impl_->limits.max_memory_bytes ||
                impl_->scene_provider->source_texture_guard_exceeded())) {
                res_out.error.code = caliper_codes::kProgramUiOverMemory;
                res_out.error.message = "Source textures and GPU masks exceed the cache or UI memory guard.";
            }
        }
        frame.record_usage(res_out);
    };

    UiFrameResult res;
    out.retried_after_gc = publication.holding();
    if (resuming) out.retried_after_gc = frame.was_retried();
    run_attempt(res);
    out.recovered_after_gc = out.retried_after_gc && res.ok();

    if (!res.ok()) {
        const bool is_guard = is_ui_runaway_guard_code(res.error.code);
        unwind_attempt();

        // With a cached frame, the single post-GC retry runs on the next frame.
        const bool allow_same_frame_retry =
            is_guard && !publication.has_frame() && !out.retried_after_gc;

        if (allow_same_frame_retry && impl_->vm->collect_garbage_and_recover()) {
            out.retried_after_gc = true;
            run_attempt(res);
            if (res.ok()) {
                out.recovered_after_gc = true;
            } else {
                unwind_attempt();
            }
        }
    }

    double elapsed_ms = std::chrono::duration<double, std::milli>(UiClock::now() - draw_t0).count();
    elapsed_ms += frame.active_time_ms();
    if (browser && impl_->vm->suspended()) {
        frame.suspend(elapsed_ms, out.retried_after_gc);
        browser->paused = std::move(work);
        parent.restore();
        if (!resuming) frame.retain_raw_sources();
        present_browser_hold();
        return out;
    }

    // A slice of another run stays private. A slice of an earlier step is shown in its order, before the next one starts.
    if (resuming && dispatch_snapshot.run != current_snapshot.run) {
        publication.clear_scan();
        if (frame.draw_backend()) {
            frame.draw_backend()->finish_key_mask_frame(false);
            unwind_attempt(true);
        }
        finish_piece_frame();
        impl_->image_pool.end_frame(true, false);
        out.source_gate = caliper::source_gate(input.bound_sources, source_step);
        hold_frame();
        return out;
    }

    out.memory_bytes = res.memory_bytes;
    out.peak_memory_bytes = std::max(res.peak_memory_bytes, impl_->vm->peak_memory_bytes());
    out.widgets_drawn = res.widgets_drawn;
    out.plot_points_drawn = res.plot_points_drawn;
    out.canvas_primitives_drawn = res.canvas_primitives_drawn;
    out.scene_views_drawn = res.scene_views_drawn;
    out.frame_ms = elapsed_ms;
    out.anim_settled = res.anim_settled;
    out.slow_frame = res.slow_frame || limits::slow_frame(elapsed_ms, quality_frame_ms());
    out.guard_usage = std::move(res.guard_usage);
    out.missing_sources = std::move(res.missing_sources);
    out.empty_sources = std::move(res.empty_sources);
    out.nan_sources = std::move(res.nan_sources);

    if (!res.ok()) {
        const bool can_hold_last_good =
            is_ui_runaway_guard_code(res.error.code) &&
            publication.has_frame() &&
            !publication.holding();
        finish_piece_frame();
        if (can_hold_last_good && publication.present(display)) {
            finish_child_scope();
            // Keep pooled textures pinned for the replayed frame and allow the
            // next frame to retry after a full collection.
            impl_->image_pool.end_frame(/*keep_existing_pins=*/true, /*pin_used=*/false);
            publication.hold_for_retry();
            impl_->vm->collect_garbage_and_recover();
            out.kept_last_good_frame = true;
            out.error = std::move(res.error);
            out.error_card = false;
            return out;
        }

        finish_child_scope();
        publication.fail(impl_->input, impl_->image_pool);
        out.error = std::move(res.error);
        out.error_card = true;
        draw_ui_error_card(content_min, content_max, out.error, look);
        return out;
    }

    if (impl_->scene_provider) {
        frame.add_sources(impl_->scene_provider->frame_sources());
    }
    out.source_gate = check_sources();
    if (!out.source_gate.complete()) {
        frame.draw_backend()->finish_key_mask_frame(false);
        unwind_attempt(true);
        finish_piece_frame();
        impl_->image_pool.end_frame(true, false);
        hold_frame();
        return out;
    }
    // A source chosen by the script is discovered before any candidate pixels escape.
    if (!out.missing_sources.empty()) {
        out.source_gate.total += out.missing_sources.size();
        out.source_gate.missing = out.missing_sources.front();
        out.source_gate.unavailable = true;
        out.source_gate.fault = true;
        frame.draw_backend()->finish_key_mask_frame(false);
        unwind_attempt(true);
        finish_piece_frame();
        impl_->image_pool.end_frame(true, false);
        hold_frame();
        return out;
    }

    if (res.scan) {
        const bool stale = publication.stage_scan(resuming, dispatch_snapshot, current_snapshot, res,
                                                  frame, impl_->scene_provider);
        frame.draw_backend()->finish_key_mask_frame(false);
        unwind_attempt(true);
        finish_piece_frame();
        impl_->image_pool.end_frame(true, false);
        hold_frame(stale ? nullptr : &*res.scan);
        // Evaluations supply the next batch. Hold all other output until the scan is complete.
        if (!stale) {
            for (auto& command : res.commands)
                if (command.name == "run.eval") out.commands.push_back(std::move(command));
        }
        out.commands_queued = out.commands.size();
        return out;
    }
    out.plots3d = frame.draw_backend()->take_plots3d();
    UiPanelPublication::PendingMaskGuard key_mask_guard{
        impl_->scene_provider, impl_->scene_provider && frame.draw_backend()->release_key_mask_frame()};
    out.area_links = frame.draw_backend()->finalize_areas();
    frame.draw_backend()->analyze_text_layout(out.clipped_text, out.overlapping_text);
    const auto scene_snapshot = impl_->scene_provider
        ? impl_->scene_provider->snapshot_sources(input.panel_id) : nullptr;
    frame.check_retention(bool(scene_snapshot));
    // GPU queue order is the barrier for source textures and scene buffers.
    // The destination acknowledges registered image uploads.
    const bool new_source = publication.new_source(out.source_gate, active_input->source_revision);
    auto done = new_source && impl_->scene_provider
        ? impl_->scene_provider->end_panel_frame() : std::function<bool()>{};
    const bool wait_for_sources = new_source &&
        ((done && !done()) || !impl_->image_pool.uploads_ready());
    UiPieceReplay candidate;
    const bool cacheable = finish_piece_frame(&candidate);
    out.widgets = frame.take_widgets();
    const bool publish_input = !browser || frame.dismissal_id() == impl_->input.dismissal();
    if (!publish_input) {
        candidate.dismiss_overlays();
        UiPieceInput::close_popups(*impl_->context->imgui);
    }

    if (!candidate.valid() || (new_source && !cacheable)) {
        impl_->context->slider_edits.discard(impl_->input.sliders);
        impl_->image_pool.end_frame(true, false);
        out.partial_frame = true;
        out.source_gate.unavailable = true;
        out.source_gate.fault = true;
        out.source_gate.missing = "View Frame Cache Unavailable";
        hold_frame();
        return out;
    }

    UiPanelPublication::Candidate next{frame, candidate, res, out, dispatch_snapshot, scene_snapshot, key_mask_guard};
    if (wait_for_sources) {
        publication.stage(display, next, std::move(done));
        hold_frame();
        return out;
    }

    bool commit_masks = true;
    if (resuming) {
        commit_masks = publication.filter_resumed(dispatch_snapshot, current_snapshot, res, impl_->scene_provider,
                                                  viewer, input, active_input);
    }
    key_mask_guard.finish(commit_masks);
    publication.publish(display, next, publish_input, cacheable);

    if (out.slow_frame) {
        host_dl->PushClipRect(body_clip.Min, body_clip.Max, false);
        draw_ui_slow_frame_mark(content_min, content_max, out.frame_ms, look, host_dl);
        host_dl->PopClipRect();
    }

    const auto& waiting_gate = frame.waiting_on();
    mark_other_step(waiting_gate ? *waiting_gate : out.source_gate, frame.snapshot_step());

    finish_child_scope();
    impl_->image_pool.end_frame(/*keep_existing_pins=*/false, /*pin_used=*/cacheable);

    out.frames = publication.advance();
    out.published = browser != nullptr;
    out.state_writes = std::move(res.state_writes);
    publication.flush_scan_writes(out);
    out.pick_write = std::move(res.pick_write);
    out.pick_writes = std::move(res.pick_writes);
    out.hover_pick = std::move(res.hover_pick);
    out.hover_writes = std::move(res.hover_writes);
    out.cursor_writes = std::move(res.cursor_writes);
    out.audio_actions = std::move(res.audio_actions);
    out.commands = std::move(res.commands);
    out.commands_queued = res.commands_queued;
    if (waiting_gate) {
        out.source_gate = *waiting_gate;
        out.loading = true;
        out.kept_last_good_frame = true;
        caliper_host::ViewLoading::observe(out.source_gate, true);
    }
    return out;
}

void UiLivePanel::cancel_actions(UiPanelHost& host) {
    host.impl_->input.cancel_actions();
    if (host.impl_->live) host.impl_->live->cancel_action();
}

const UiFrameInput* UiLivePanel::linked_frame(const UiPanelHost& host, int frame) {
    const auto& panel = host.impl_->live;
    return panel ? panel->displayed_frame(frame) : nullptr;
}

UiPanelDrawOutput UiLivePanel::draw_linked(UiPanelHost& host, ImVec2 min, ImVec2 max, const UiFrameInput& input,
                                          const UiLookColors& look, Placement& placement,
                                          UiLiveFrameBudget* display_budget) {
    auto& impl = *host.impl_;
    if (!impl.live || impl.refused || impl.foreign_review)
        return host.draw(min, max, input, look, false, display_budget);
    host.control_press();
    placement.publication = &impl.publication;
    auto out = impl.live->draw(min, max, input, look, display_budget, &placement);
    impl.publication.set_frame_count(out.frames);
    host.control_press(input.panel_id);
    return out;
}

void UiPanelHost::stop() {
    if (impl_->live && impl_->has_piece) impl_->live->stop();
}

void UiPanelHost::restart() {
    if (impl_->live && impl_->has_piece)
        impl_->live->load(impl_->program_id, impl_->source, impl_->limits, true);
}

bool UiPanelHost::busy() const { return impl_->live && impl_->live->busy(); }
bool UiPanelHost::frame_suspended() const { return impl_->browser && impl_->browser->paused; }

bool UiPanelHost::stopped() const {
    return impl_->browser ? impl_->browser->stopped : impl_->live && impl_->live->stopped;
}

std::optional<bool> UiPanelHost::compiled() const {
    if (!impl_->has_piece || stopped()) return std::nullopt;
    if (impl_->live) return impl_->live->compiled();
    if (impl_->browser &&
        (impl_->browser->load || (!impl_->vm->ready() && impl_->vm->suspended()))) return false;
    if (impl_->vm->ready()) return true;
    return std::nullopt;
}

bool UiPanelHost::control_press() { return control_press({}); }

bool UiPanelHost::control_press(const std::string& panel_id) {
    // The pointer targets the last display. A name targets the button that
    // the panel just drew, including a Stop above a loading surface.
    const auto pressed = [&](auto& control, bool visible) {
        if (panel_id.empty()) return control.pressed();
        return visible && ControlPress::take("ui:" + panel_id + (stopped() ? ":Restart" : ":Stop"));
    };
    if (!impl_->has_piece) return false;
    if (auto* browser = impl_->browser.get()) {
        if (!pressed(browser->panel_control, browser->panel_control.visible())) return false;
        const bool restart = browser->stopped;
        impl_->discard_browser_work();
        impl_->vm = std::make_unique<UiVm>();
        browser->stopped = !restart;
        browser->load = restart;
    } else {
        if (!impl_->live || !pressed(*impl_->live, impl_->live->control_visible())) return false;
        if (stopped()) restart();
        else stop();
    }
    return true;
}

void UiPanelHost::reset_frames() {
    if (impl_->browser) {
        impl_->discard_browser_work();
        impl_->vm = std::make_unique<UiVm>();
        impl_->browser->load = impl_->has_piece;
        impl_->publication.set_frame_count(0);
    }
    if (impl_->live && impl_->has_piece) {
        impl_->live->load(impl_->program_id, impl_->source, impl_->limits);
        return;
    }
    impl_->input.reset();
    impl_->publication.reset_frames(impl_->image_pool, impl_->browser != nullptr);
}

const UiDiagnostic& UiPanelHost::diagnostic() const {
    if (impl_->live && !impl_->refused) return impl_->live->diagnostic;
    return impl_->refused ? impl_->refusal : impl_->vm->diagnostic();
}

std::uint64_t UiPanelHost::frames_drawn() const {
    return impl_->publication.frame_count();
}

double UiPanelHost::quality_frame_ms() const {
    return impl_->limits.quality_frame_ms;
}

std::size_t UiPanelHost::collect_garbage() {
    return impl_->vm ? impl_->vm->collect_garbage() : current_memory_bytes();
}

std::size_t UiPanelHost::current_memory_bytes() const {
    if (impl_->live) return impl_->live->current_memory_bytes;
    return impl_->vm->current_memory_bytes();
}

std::size_t UiPanelHost::peak_memory_bytes() const {
    if (impl_->live) return impl_->live->peak_memory_bytes;
    return impl_->vm->peak_memory_bytes();
}

const UiPieceInput& UiPanelHost::piece_input() const {
    return impl_->input;
}

}  // namespace caliper_ui
