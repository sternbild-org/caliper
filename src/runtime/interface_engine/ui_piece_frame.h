// Keep the input, draw state and recovery marks of one private piece frame.
// The panel owns publication. A browser can suspend this frame between draws.
#pragma once

#include "core/source_gate.h"
#include "runtime/interface_engine/ui_frame.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_imgui_internal.h"
#include "runtime/interface_engine/ui_imgui_look.h"
#include "runtime/interface_engine/ui_imgui_plot.h"
#include "runtime/interface_engine/ui_limits.h"
#include "runtime/interface_engine/ui_raw_source.h"
#include "runtime/interface_engine/ui_render_owner.h"
#include "runtime/ui/ui_recovery.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace caliper_ui {

struct PieceContext;
class UiImageTexturePool;
class UiPieceContextScope;
class UiPieceInput;
class UiPieceReplay;
class UiVm;
struct UiStagedScan;

// The backend borrows the look, widgets and input for the entire private
// frame. Keep the recovery marks with their windows until Render or rollback.
class UiPieceFrame {
public:
    struct Host {
        PieceContext& context;
        UiPieceInput& input;
        UiImageTexturePool& image_pool;
        UiSceneProvider* scene_provider;
        const std::shared_ptr<const UiSceneProvider::SourceSnapshot>& shown_scene_sources;
        const UiStagedScan& scan;
        const std::string& program_id;
        UiVm* vm;
        const UiFrameLimits& limits;
    };

    // The source callback points into this frame, also while the browser holds it.
    UiPieceFrame() = default;
    UiPieceFrame(const UiPieceFrame&) = delete;
    UiPieceFrame& operator=(const UiPieceFrame&) = delete;
    int render_frame_id() const { return render_frame; }
    bool has_external_input() const { return has_external_sources; }
    const std::optional<caliper::SourceGate>& waiting_on() const { return waiting_gate; }
    std::optional<std::int64_t> snapshot_step() const { return source_step; }
    const UiFrameInput& script_input() const { return *input; }
    const nlohmann::json& initial_states() const { return display_states; }
    ImGuiUiBackend* draw_backend() const { return backend.get(); }
    double active_time_ms() const { return active_ms; }
    bool was_retried() const { return retried; }
    std::uint64_t dismissal_id() const { return dismissal; }

    void start_sources(const UiFrameInput& original, std::optional<std::int64_t> step, UiSceneProvider* provider,
                       const std::shared_ptr<const UiSceneProvider::SourceSnapshot>& shown);
    void add_sources(const std::vector<caliper::BoundSource>& sources);
    caliper::SourceGate check_sources() const;
    void set_input(const UiFrameInput& original, ImVec2 size, bool browser);
    void use_shown_sources(const caliper::SourceGate& gate, const UiFrameInput& shown);
    // Read the stored sources of the first stage. The replies to evaluations stay those of this frame.
    void use_scan_sources(const UiStagedScan& scan);
    // Move the sources of this first stage of a live scan into `scan`. The frame draws no more after it.
    void keep_scan_sources(UiStagedScan& scan, UiSceneProvider* provider);
    void prepare_script(const nlohmann::json& writes, const caliper::SourceGate& gate, const UiFrameInput& source_input);
    void record_usage(UiFrameResult& res_out);
    void suspend(double elapsed_ms, bool retried_after_gc);
    void check_retention(bool has_snapshot);
    std::shared_ptr<UiFrameInput> retain_input();
    std::vector<UiWidgetRect> take_widgets();
    void retain_raw_sources();
    void select(PieceContext& context);
    void begin(Host host, const UiPieceContextScope& parent, const ImGuiViewport& viewport,
               const ImRect& body_clip, const UiLookColors& look, ImVec2 size, bool stock_plot_selection,
               const ImRect& content, ImGuiID body);
    void make_backend(Host host);
    void unwind(UiImageTexturePool* restart, bool keep_popup_dismissal = false);
    bool finish(ImGuiContext* destination, UiPieceReplay* frame = nullptr);

private:
    struct DrawListMark {
        ImDrawList* dl = nullptr;
        int cmd_size = 0;
        int idx_size = 0;
        int vtx_size = 0;
        unsigned int vtx_current_idx = 0;
        unsigned int last_cmd_elem_count = 0;
        int clip_stack_size = 0;
        int tex_stack_size = 0;
        int path_size = 0;
        int cb_data_size = 0;
        ImDrawCmdHeader cmd_header{};
    };

    struct SavedWindowLayout {
        ImVec2 cursor_pos{};
        ImVec2 cursor_pos_prev_line{};
        ImVec2 cursor_max_pos{};
        ImVec2 ideal_max_pos{};
        ImVec2 curr_line_size{};
        ImVec2 prev_line_size{};
        float curr_line_text_base_offset = 0.0f;
        float prev_line_text_base_offset = 0.0f;
        ImVec1 indent{};
        ImVec1 group_offset{};
        bool is_same_line = false;
        bool is_set_pos = false;
        int child_windows_size = 0;
    };

    static DrawListMark mark_draw_list(ImDrawList* dl);
    static void restore_draw_list(const DrawListMark& m);
    static SavedWindowLayout save_window_layout(const ImGuiWindow* win);
    static void restore_window_layout(ImGuiWindow* win, const SavedWindowLayout& s);

    std::optional<UiFrameInput> input;
    std::function<void(std::string_view)> source_read;
    std::vector<caliper::BoundSource> bound_sources;
    // The step of the snapshot at the start of this frame, or none for a live run.
    std::optional<std::int64_t> source_step;
    std::optional<caliper::SourceGate> waiting_gate;
    bool has_external_sources = false;
    bool retainable = true;
    std::map<std::string, UiRawSource> retained_sources;
    UiLookColors piece_look;
    ImFont* table_font = nullptr;
    std::shared_ptr<UiPlotAppearanceHistory> plot_history;
    ImGuiID body_id = 0;
    ImVec2 content_min, content_max;
    int control_colors_pushed = 0;
    int control_vars_pushed = 0;
    bool control_font_pushed = false;
    ImGuiWindow* child_win = nullptr;
    DrawListMark child_dl_mark;
    SavedWindowLayout saved_layout;
    caliper_host::UiCheckpoint inner_cp;
    ImVector<ImGuiPopupData> open_popups;
    int tooltip_count = 0;
    ImGuiWindow* previous_tooltip = nullptr;
    ImGuiWindow* nav_window = nullptr;
    static constexpr ImGuiWindowFlags overlay_flags = ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip;
    struct OverlayState {
        ImGuiWindow* window;
        int last_frame_active;
        ImS8 hidden_skip;
        ImS8 hidden_measure;
        ImS8 hidden_render;
        bool hidden;
    };
    ImVector<OverlayState> overlays;
    UiWidgetRecords widgets;
    std::map<std::string, UiGuardEntry> attempt_usage;
    std::unique_ptr<ImGuiUiBackend> backend;
    int render_frame = UiPieceRenderOwner::frame();
    double active_ms = 0;
    bool scene_open = false;
    bool retried = false;
    std::uint64_t dismissal = 0;
    nlohmann::json display_states;
};

}  // namespace caliper_ui
