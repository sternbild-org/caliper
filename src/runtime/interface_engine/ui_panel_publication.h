// Keep the shown frame and the candidate until the frame thread can publish the next picture.
// The host owns the VM, contexts and input router. Each display and candidate borrows them for one draw.
// An incomplete upload leaves the shown frame in place.
#pragma once

#include "core/source_gate.h"
#include "runtime/interface_engine/ui_frame.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_input.h"
#include "runtime/interface_engine/ui_piece_frame.h"
#include "runtime/interface_engine/ui_replay.h"
#include "runtime/interface_engine/ui_snapshot_filter.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace caliper_ui {

class UiImageTexturePool;
class UiPieceContextScope;

class UiPanelPublication {
public:
    struct Display {
        UiPieceFrame::Host host;
        const UiPieceContextScope& parent;
        bool browser;
        bool (*suspended)(const UiVm&);
        ImGuiWindow* host_child;
        ImVec2 content_min;
        ImRect body_clip;
        ImRect surface_clip;

        UiPiecePopup project_popup(UiPieceReplay& frame, std::vector<UiPieceInput::HitRect>& popup_rects) const;
        bool present(UiPieceReplay& frame, bool publish_input = false) const;
    };

    struct PendingMaskGuard {
        UiSceneProvider* provider = nullptr;
        bool active = false;
        void finish(bool commit);
        ~PendingMaskGuard();
    };

    struct Candidate {
        UiPieceFrame& frame;
        UiPieceReplay& pixels;
        UiFrameResult& result;
        UiPanelDrawOutput& output;
        const UiDispatchSnapshot& snapshot;
        const std::shared_ptr<const UiSceneProvider::SourceSnapshot>& sources;
        PendingMaskGuard& masks;
    };

    struct Promotion {
        caliper::SourceGate current_gate;
        UiSnapshotFilterResult filter;
        bool commit_masks;
    };

    void discard_browser_work(UiImageTexturePool& image_pool);
    void discard_pending(UiImageTexturePool& image_pool, bool browser);
    void replace_piece(UiImageTexturePool& image_pool, bool browser);
    void reset_frames(UiImageTexturePool& image_pool, bool browser);
    void prepare_destination(ImGuiContext* destination, UiImageTexturePool& image_pool);
    void dismiss_overlays();
    void clear_shown();
    void fail(UiPieceInput& input, UiImageTexturePool& image_pool);

    const auto& scene_sources() const { return shown_scene_sources; }
    const UiFrameInput* retained_input() const { return shown_input.get(); }
    std::optional<std::int64_t> step() const { return shown_step; }
    std::optional<std::int64_t> cursor_step() const;
    bool has_frame() const { return last_good_frame.valid(); }
    bool holding() const { return holding_last_good_frame; }
    void hold_for_retry();
    UiPiecePopup project_popup(const Display& display, std::vector<UiPieceInput::HitRect>& hits);
    bool present(const Display& display);
    bool replay_stopped(const Display& display) const;
    void hold_frame(const Display& display, UiPanelDrawOutput& out);

    bool check_pending(const Display& display, const caliper::SourceGate& gate, std::string_view run);
    bool waiting_for_sources(const caliper::SourceGate& gate, const UiPieceFrame& frame) const;
    bool uploads_ready(UiImageTexturePool& image_pool) const;
    Promotion promote(const Display& display, const UiFrameInput& input, bool viewer, UiPanelDrawOutput& out);
    bool new_source(const caliper::SourceGate& gate, std::uint64_t revision) const;
    void stage(const Display& display, Candidate next, std::function<bool()>&& done);
    void publish(const Display& display, Candidate next, bool publish_input, bool cacheable);

    const UiStagedScan& stages() const { return active_scan; }
    void clear_scan();
    void prepare_script(UiPieceFrame& frame, const UiDispatchSnapshot& current_snapshot, const caliper::SourceGate& gate,
                        const UiFrameInput& source_input);
    bool stage_scan(bool resuming, const UiDispatchSnapshot& dispatch_snapshot,
                    const UiDispatchSnapshot& current_snapshot, const UiFrameResult& res,
                    UiPieceFrame& frame, UiSceneProvider* provider);
    void flush_scan_writes(UiPanelDrawOutput& out);
    bool filter_resumed(const UiDispatchSnapshot& dispatch_snapshot, const UiDispatchSnapshot& current_snapshot,
                        UiFrameResult& res, UiSceneProvider* scene_provider, bool viewer,
                        const UiFrameInput& input, const UiFrameInput* active_input);

    std::uint64_t frame_count() const { return frames; }
    void set_frame_count(std::uint64_t count);
    std::uint64_t advance();

private:
    void clear_pending_upload(bool browser);

    UiPieceReplay last_good_frame;
    UiPieceReplay pending_frame;
    std::shared_ptr<UiFrameInput> shown_input;
    std::shared_ptr<UiFrameInput> pending_input;
    std::shared_ptr<const UiSceneProvider::SourceSnapshot> shown_scene_sources;
    std::shared_ptr<const UiSceneProvider::SourceSnapshot> pending_scene_sources;
    UiPanelDrawOutput pending_output;
    // Display snapshot at the script frame of a pending upload, its read
    // dependencies, and any staged scan state.
    nlohmann::json pending_states;
    std::map<std::string, double> pending_params;
    std::map<std::string, UiKeySpaceSnapshot> pending_key_spaces;
    nlohmann::json pending_selections;
    std::string pending_run;
    std::optional<std::int64_t> pending_cursor_step;
    std::set<std::string> pending_state_reads;
    std::set<std::string> pending_param_reads;
    std::set<std::string> pending_key_space_reads;
    std::set<std::string> pending_mutated_mask_spaces;
    std::map<std::string, std::shared_ptr<const void>> pending_mask_captures;
    UiStagedScan pending_staged_scan;
    UiStagedScan active_scan;
    UiAudioInfo pending_audio;
    std::int64_t upload_start = 0;
    std::function<bool()> uploads_done;
    std::optional<std::int64_t> shown_step;
    std::uint64_t shown_revision = 0;
    std::uint64_t pending_revision = 0;
    bool holding_last_good_frame = false;
    nlohmann::json scan_writes = nlohmann::json::object();
    std::uint64_t frames = 0;
};

}  // namespace caliper_ui
