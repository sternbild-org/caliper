// Publish the next complete picture and apply the effects of its input snapshot.
#include "runtime/interface_engine/ui_panel_publication.h"

#include "protocol/base/load_log.h"
#include "runtime/interface_engine/ui_context.h"
#include "runtime/interface_engine/ui_image_texture_pool.h"
#include "runtime/interface_engine/ui_piece_context_scope.h"
#include "runtime/interface_engine/ui_vm.h"

#include <algorithm>
#include <utility>

namespace caliper_ui {
namespace {

bool audio_actions_match_clips(const UiAudioInfo& before,
                               const UiAudioInfo& now,
                               const std::vector<UiAudioAction>& actions) {
    if (actions.empty()) return true;
    if (!before.enabled || !now.enabled) return false;

    // A play action selects the clip for any pause or seek that follows.
    std::string_view active = now.active_source;
    for (const auto& action : actions) {
        if (action.kind == UiAudioAction::Kind::play) {
            active = action.source;
        } else if (active != action.source) {
            return false;
        }

        if (action.source.empty()) continue;
        const auto previous = before.clips.find(action.source);
        const auto current = now.clips.find(action.source);
        if (previous == before.clips.end() || current == now.clips.end()) return false;
        const auto& a = previous->second;
        const auto& b = current->second;
        if (a.key != b.key || a.sample_rate != b.sample_rate ||
            a.channels != b.channels || a.frames != b.frames) return false;
    }
    return true;
}

} // namespace

void UiPanelPublication::clear_pending_upload(bool browser) {
    if (browser) pending_audio = {};
    pending_states = nullptr;
    pending_params.clear();
    pending_key_spaces.clear();
    pending_selections = nullptr;
    pending_run.clear();
    pending_cursor_step.reset();
    pending_state_reads.clear();
    pending_param_reads.clear();
    pending_key_space_reads.clear();
    pending_mutated_mask_spaces.clear();
    pending_mask_captures.clear();
    pending_staged_scan.clear();
}

void UiPanelPublication::discard_pending(UiImageTexturePool& image_pool, bool browser) {
    pending_frame.clear();
    clear_pending_upload(browser);
    image_pool.discard_pending();
    pending_input.reset();
    pending_scene_sources.reset();
    pending_output = {};
    uploads_done = {};
}

void UiPanelPublication::discard_browser_work(UiImageTexturePool& image_pool) {
    last_good_frame.dismiss_overlays();
    shown_input.reset();
    shown_scene_sources.reset();
    discard_pending(image_pool, true);
    scan_writes = nlohmann::json::object();
    active_scan.clear();
    holding_last_good_frame = false;
}

void UiPanelPublication::replace_piece(UiImageTexturePool& image_pool, bool browser) {
    last_good_frame.clear();
    pending_frame.clear();
    clear_pending_upload(browser);
    active_scan.clear();
    shown_input.reset();
    shown_scene_sources.reset();
    pending_input.reset();
    pending_scene_sources.reset();
    uploads_done = {};
    shown_step.reset();
    image_pool.unpin_all();
    holding_last_good_frame = false;
    scan_writes.clear();
}

void UiPanelPublication::reset_frames(UiImageTexturePool& image_pool, bool browser) {
    last_good_frame.clear();
    pending_frame.clear();
    clear_pending_upload(browser);
    active_scan.clear();
    image_pool.discard_pending();
    shown_input.reset();
    pending_input.reset();
    shown_scene_sources.reset();
    pending_scene_sources.reset();
    pending_output = {};
    uploads_done = {};
    shown_step.reset();
    holding_last_good_frame = false;
    scan_writes = nlohmann::json::object();
}

void UiPanelPublication::prepare_destination(ImGuiContext* destination, UiImageTexturePool& image_pool) {
    if (last_good_frame.valid() && !last_good_frame.belongs_to(destination)) {
        last_good_frame.clear();
        image_pool.unpin_all();
        shown_input.reset();
        shown_scene_sources.reset();
        shown_step.reset();
        holding_last_good_frame = false;
    }
}

void UiPanelPublication::dismiss_overlays() {
    last_good_frame.dismiss_overlays();
    pending_frame.dismiss_overlays();
}

void UiPanelPublication::clear_shown() {
    last_good_frame.clear();
    shown_input.reset();
    shown_scene_sources.reset();
}

void UiPanelPublication::fail(UiPieceInput& input, UiImageTexturePool& image_pool) {
    last_good_frame.clear();
    input.release();
    shown_input.reset();
    shown_scene_sources.reset();
    image_pool.end_frame(/*keep_existing_pins=*/false, /*pin_used=*/false);
    holding_last_good_frame = false;
}

std::optional<std::int64_t> UiPanelPublication::cursor_step() const {
    return shown_input ? ui_cursor_step(*shown_input) : std::nullopt;
}

void UiPanelPublication::hold_for_retry() {
    holding_last_good_frame = true;
}

UiPiecePopup UiPanelPublication::Display::project_popup(
    UiPieceReplay& frame, std::vector<UiPieceInput::HitRect>& popup_rects) const {
    if (!frame.belongs_to(parent.imgui))
        return UiPiecePopup::None;
    std::vector<UiPieceOverlay> overlays;
    UiPiecePopup popup;
    if (browser && (suspended(*host.vm) || !host.context.imgui)) {
        popup = frame.recorded_popup(content_min, surface_clip, overlays);
    } else
    {
        auto& piece = *host.context.imgui;
        popup = frame.project_popup(piece, content_min, surface_clip, overlays);
        if (popup == UiPiecePopup::Clipped) {
            UiPieceInput::close_popups(piece);
            frame.dismiss_popups();
        }
    }
    for (const auto& overlay : overlays)
        popup_rects.push_back({overlay.rect.Min, overlay.rect.Max});
    return popup;
}

bool UiPanelPublication::Display::present(UiPieceReplay& frame, bool publish_input) const {
    std::vector<UiPieceInput::HitRect> popup_rects;
    const auto popup = project_popup(frame, popup_rects);
    if (!frame.replay(host_child, content_min, body_clip, surface_clip, host.input.sliders.motion())) {
        host.input.release();
        return false;
    }
    host.input.accept_hits(popup_rects, popup);
    if (publish_input)
        host.input.finish(*parent.imgui, *host.context.imgui);
    return true;
}

UiPiecePopup UiPanelPublication::project_popup(
    const Display& display, std::vector<UiPieceInput::HitRect>& hits) {
    return display.project_popup(last_good_frame, hits);
}

bool UiPanelPublication::present(const Display& display) {
    return display.present(last_good_frame);
}

bool UiPanelPublication::replay_stopped(const Display& display) const {
    return last_good_frame.replay(display.host_child, display.content_min, display.body_clip, display.surface_clip);
}

void UiPanelPublication::hold_frame(const Display& display, UiPanelDrawOutput& out) {
    out.kept_last_good_frame = !out.source_gate.unavailable &&
        present(display);
    out.loading = !out.source_gate.unavailable;
    out.empty_state = out.source_gate.unavailable;
    if (out.source_gate.unavailable) {
        clear_scan();
        clear_shown();
        shown_step.reset();
        out.shown_step.reset();
        display.host.input.release();
    }
    out.widgets.clear();
    out.state_writes.clear();
    out.pick_write.reset();
    out.pick_writes.clear();
    out.hover_pick.reset();
    out.hover_writes.clear();
    out.cursor_writes.clear();
    out.audio_actions.clear();
    out.commands.clear();
    out.commands_queued = 0;
}

bool UiPanelPublication::check_pending(
    const Display& display, const caliper::SourceGate& gate, std::string_view run) {
    const bool pending_run_changed = run != pending_run;
    if (pending_frame.valid() && (!pending_frame.belongs_to(display.parent.imgui) ||
        gate.unavailable || pending_run_changed)) {
        // A destination change or a run switch invalidates an outstanding upload.
        display.host.context.slider_edits.discard(display.host.input.sliders);
        discard_pending(display.host.image_pool, display.browser);
        if (pending_run_changed) clear_scan();
    }
    return pending_frame.valid();
}

bool UiPanelPublication::waiting_for_sources(const caliper::SourceGate& gate, const UiPieceFrame& frame) const {
    return !gate.complete() &&
        (gate.unavailable || !last_good_frame.valid() || !shown_input ||
         (frame.has_external_input() && !shown_scene_sources));
}

bool UiPanelPublication::uploads_ready(UiImageTexturePool& image_pool) const {
    return (!uploads_done || uploads_done()) &&
        image_pool.uploads_ready() &&
        pending_frame.uploads_ready();
}

UiPanelPublication::Promotion UiPanelPublication::promote(
    const Display& display, const UiFrameInput& input, bool viewer, UiPanelDrawOutput& out) {
    auto* scene_provider = display.host.scene_provider;
    const bool browser = display.browser;
    if (caliper_load::file) caliper_load::record("gpu.upload_wait", display.host.program_id, upload_start, caliper_load::now());
    display.host.image_pool.promote_pending();
    last_good_frame = std::move(pending_frame);
    pending_frame.clear();
    shown_input = std::move(pending_input);
    shown_scene_sources = std::move(pending_scene_sources);
    auto current_gate = out.source_gate;
    out = std::move(pending_output);
    // Keep display edits made while the frame waited. Compare against
    // pre-overlay display states and keep staged scan writes separate.
    const UiDispatchSnapshot pending_snapshot{
        pending_states,
        pending_params,
        pending_key_spaces,
        pending_selections,
        pending_run,
        pending_cursor_step,
    };
    auto filter = filter_published_outputs(
        pending_snapshot,
        make_dispatch_snapshot(input),
        pending_state_reads,
        pending_param_reads,
        pending_key_space_reads,
        pending_staged_scan.active() ? &pending_staged_scan : nullptr,
        out.state_writes,
        out.pick_writes,
        out.pick_write,
        out.cursor_writes,
        out.commands,
        out.commands_queued,
        pending_mutated_mask_spaces,
        viewer && !out.hover_pick && out.hover_writes.empty() && out.audio_actions.empty());
    if (browser && (filter.dropped_effects ||
                    !audio_actions_match_clips(pending_audio, input.audio, out.audio_actions))) {
        out.audio_actions.clear();
    }
    const bool commit_masks = !filter.dropped_effects && !filter.dropped_picks && !filter.key_space_conflict;
    if (commit_masks && scene_provider && !pending_mask_captures.empty()) {
        scene_provider->set_key_spaces(&input.key_spaces);
        for (const auto& [space, cap] : pending_mask_captures) {
            if (cap) scene_provider->apply_captured_key_mask(space, cap);
        }
        pending_mask_captures.clear();
        scene_provider->set_key_spaces(nullptr);
    }
    display.host.context.slider_edits.present(display.host.input.sliders, out.cursor_writes,
        {pending_states, pending_state_reads, out.state_writes});
    clear_pending_upload(browser);
    shown_step = out.source_gate.step;
    shown_revision = pending_revision;
    out.shown_step = shown_step;
    display.present(last_good_frame, true);
    if (!last_good_frame.cacheable()) last_good_frame.clear();
    return {std::move(current_gate), std::move(filter), commit_masks};
}

bool UiPanelPublication::new_source(const caliper::SourceGate& gate, std::uint64_t revision) const {
    return gate.total > 0 &&
        (!last_good_frame.valid() || shown_revision != revision ||
         shown_step != gate.step);
}

void UiPanelPublication::PendingMaskGuard::finish(bool commit) {
    if (std::exchange(active, false) && provider) provider->finish_key_mask_frame(commit);
}

UiPanelPublication::PendingMaskGuard::~PendingMaskGuard() { finish(false); }

void UiPanelPublication::stage(const Display& display, Candidate next, std::function<bool()>&& done) {
    auto& [frame, candidate, res, out, dispatch_snapshot, scene_snapshot, key_mask_guard] = next;
    const auto* active_input = &frame.script_input();
    auto* scene_provider = display.host.scene_provider;
    const bool browser = display.browser;
    pending_frame = std::move(candidate);
    display.host.image_pool.end_frame(true, true);
    pending_revision = active_input->source_revision;
    pending_input = frame.retain_input();
    pending_scene_sources = scene_snapshot;
    if (caliper_load::file) upload_start = caliper_load::now();
    uploads_done = std::move(done);
    out.state_writes = std::move(res.state_writes);
    pending_states = dispatch_snapshot.states;
    pending_params = dispatch_snapshot.params;
    pending_key_spaces = dispatch_snapshot.key_spaces;
    pending_selections = dispatch_snapshot.selections;
    pending_run = dispatch_snapshot.run;
    pending_cursor_step = dispatch_snapshot.cursor_step;
    pending_state_reads = std::move(res.state_reads);
    pending_param_reads = std::move(res.param_reads);
    pending_key_space_reads = std::move(res.key_space_reads);
    pending_mutated_mask_spaces = scene_provider
        ? scene_provider->mutated_key_mask_spaces() : std::set<std::string>{};
    pending_mask_captures.clear();
    if (scene_provider) {
        for (const auto& space : pending_mutated_mask_spaces) {
            if (auto cap = scene_provider->capture_key_mask_selection(space))
                pending_mask_captures.emplace(space, std::move(cap));
        }
    }
    key_mask_guard.finish(false);
    pending_staged_scan = std::move(active_scan);
    active_scan.clear();
    scan_writes.clear();
    out.pick_write = std::move(res.pick_write);
    out.pick_writes = std::move(res.pick_writes);
    out.hover_pick = std::move(res.hover_pick);
    out.hover_writes = std::move(res.hover_writes);
    out.cursor_writes = std::move(res.cursor_writes);
    out.audio_actions = std::move(res.audio_actions);
    if (browser && !out.audio_actions.empty()) pending_audio = active_input->audio;
    out.commands = std::move(res.commands);
    out.commands_queued = res.commands_queued;
    pending_output = out;
}

void UiPanelPublication::publish(const Display& display, Candidate next, bool publish_input, bool cacheable) {
    auto& [frame, candidate, res, out, dispatch_snapshot, scene_snapshot, key_mask_guard] = next;
    const auto* active_input = &frame.script_input();
    shown_step = out.source_gate.step;
    shown_revision = active_input->source_revision;
    shown_input = frame.retain_input();
    shown_scene_sources = scene_snapshot;
    out.shown_step = shown_step;
    holding_last_good_frame = false;
    display.host.context.slider_edits.present(display.host.input.sliders, res.cursor_writes,
        {dispatch_snapshot.states, res.state_reads, res.state_writes});
    display.present(candidate, publish_input);
    if (cacheable)
        last_good_frame = std::move(candidate);
    else
        last_good_frame.clear();
}

void UiPanelPublication::clear_scan() {
    scan_writes.clear();
    active_scan.clear();
}

void UiPanelPublication::prepare_script(
    UiPieceFrame& frame, const UiDispatchSnapshot& current_snapshot, const caliper::SourceGate& gate,
    const UiFrameInput& source_input) {
    if (!active_scan.live_sources && active_scan.active() &&
        (!active_scan.reads(ui_cursor_step(frame.script_input())) || staged_scan_stale(active_scan, current_snapshot))) {
        clear_scan();
    }
    frame.prepare_script(scan_writes, gate, source_input);
}

bool UiPanelPublication::stage_scan(
    bool resuming, const UiDispatchSnapshot& dispatch_snapshot,
    const UiDispatchSnapshot& current_snapshot, const UiFrameResult& res,
    UiPieceFrame& frame, UiSceneProvider* provider) {
    const bool stale = resuming && scan_stage_stale(dispatch_snapshot, current_snapshot,
            active_scan.active() ? &active_scan : nullptr,
            res.state_reads, res.param_reads, res.key_space_reads, res.state_writes);
    if (stale) {
        clear_scan();
    } else {
        active_scan.record_stage(dispatch_snapshot, res.state_reads, res.param_reads,
                                 res.key_space_reads, res.state_writes);
        frame.keep_scan_sources(active_scan, provider);
        for (const auto& write : res.state_writes) scan_writes[write.id] = write.value;
    }
    return stale;
}

void UiPanelPublication::flush_scan_writes(UiPanelDrawOutput& out) {
    for (const auto& [id, value] : scan_writes.items()) {
        const std::string write_id = id;
        auto current = std::find_if(out.state_writes.begin(), out.state_writes.end(),
                                    [&](const auto& write) { return write.id == write_id; });
        if (current == out.state_writes.end()) out.state_writes.push_back({write_id, value});
    }
    clear_scan();
}

bool UiPanelPublication::filter_resumed(
    const UiDispatchSnapshot& dispatch_snapshot, const UiDispatchSnapshot& current_snapshot,
    UiFrameResult& res, UiSceneProvider* scene_provider, bool viewer,
    const UiFrameInput& input, const UiFrameInput* active_input) {
    const auto filter = filter_published_outputs(
        dispatch_snapshot, current_snapshot, res.state_reads, res.param_reads, res.key_space_reads,
        active_scan.active() ? &active_scan : nullptr, res.state_writes, res.pick_writes,
        res.pick_write, res.cursor_writes, res.commands, res.commands_queued,
        scene_provider ? scene_provider->mutated_key_mask_spaces() : std::set<std::string>{},
        viewer && !res.hover_pick && res.hover_writes.empty() && res.audio_actions.empty());
    if (filter.dropped_effects ||
        !audio_actions_match_clips(active_input->audio, input.audio, res.audio_actions)) {
        res.audio_actions.clear();
    }
    const bool commit_masks = !filter.dropped_effects && !filter.dropped_picks && !filter.key_space_conflict;
    if (scene_provider) {
        if (!commit_masks) scene_provider->skip_key_mask_merge({""});
        scene_provider->skip_key_mask_merge(filter.skipped_mask_spaces);
    }
    if (filter.dropped_effects) {
        res.hover_pick.reset();
        res.hover_writes.clear();
    }
    clear_scan();
    return commit_masks;
}

void UiPanelPublication::set_frame_count(std::uint64_t count) {
    frames = count;
}

std::uint64_t UiPanelPublication::advance() {
    return ++frames;
}

}  // namespace caliper_ui
