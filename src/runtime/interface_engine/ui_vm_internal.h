#pragma once

#include "runtime/interface_engine/ui_anim.h"
#include "runtime/interface_engine/ui_canvas_path.h"
#include "runtime/interface_engine/ui_cursor_library.h"
#include "runtime/interface_engine/ui_draw_scope.h"
#include "runtime/interface_engine/ui_image_raster.h"
#include "runtime/interface_engine/ui_number_format.h"
#include "runtime/interface_engine/ui_audio_vm.h"
#include "runtime/interface_engine/ui_vm.h"

#include "lua.h"
#include "lualib.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace caliper_ui {

class UiLayoutScope {
public:
    void check_nesting(lua_State* state) const;
    void check_table(lua_State* state) const;
    void check_tab_bar(lua_State* state) const;
    void enter() { ++nesting_; }
    void leave() { --nesting_; }
    bool controls_match(const UiLayoutScope& entry) const;

    bool table_open() const { return tables_ > 0; }
    bool tab_bar_open() const { return tab_bars_ > 0; }
    bool tab_item_open() const { return tab_items_ > 0; }
    int area_depth() const { return areas_; }

    void begin_table() { ++tables_; }
    void begin_tab_bar() { ++tab_bars_; }
    void begin_tab_item() { ++tab_items_; }
    void begin_disabled() { ++disabled_; }
    void begin_area() { ++areas_; }
    void end_table(UiBackend& backend);
    void end_tab_bar(UiBackend& backend);
    void end_tab_item(UiBackend& backend);
    void end_disabled(UiBackend& backend);
    void end_area(UiBackend& backend);

    void reset() { *this = {}; }
    void abort(UiBackend& backend);
    void finish(UiBackend& backend);

private:
    void finish_disabled(UiBackend& backend);

    int tables_ = 0;
    int tab_bars_ = 0;
    int tab_items_ = 0;
    int disabled_ = 0;
    int areas_ = 0;
    int nesting_ = 0;
};

struct MemoryBudget {
    std::size_t current_bytes = 0;
    std::size_t peak_bytes = 0;
    std::size_t max_bytes = limits::kMemoryBytesMax;
    std::size_t last_collected_live_bytes = 0;
    bool exceeded = false;
};

struct UiVm::Impl {
    // Declared first so lua_close() inside ~Impl() always runs while memory is valid.
    MemoryBudget memory;
    UiFrameLimits limits;
    UiDiagnostic diagnostic;

    lua_State* L = nullptr;
    lua_State* T = nullptr;
    int thread_ref = LUA_NOREF;
    int draw_ref = LUA_NOREF;
    bool ready = false;

    std::atomic_bool* stop = nullptr;
    bool canceled = false;
    bool interrupted() {
        if (stop && stop->load(std::memory_order_relaxed)) canceled = true;
        return canceled;
    }
    std::uint64_t synchronous_steps = 0;

    double deadline_ms = 0;
    double late_slice_ms = 0;
    bool resume_instruction = false;
    int prepare_ref = LUA_NOREF;
    int export_ref = LUA_NOREF;
    UiCursorLibrary cursor;
    ScopedUiAudioFrame::State audio;
    std::chrono::steady_clock::time_point paused_at{};

    // Active frame execution state.
    std::chrono::steady_clock::time_point frame_start{};
    bool limits_exceeded = false;
    std::string limits_error_msg;
    // The frame host memory guard covers the native memory that one frame allocates.
    bool host_check_pending = false;
    bool host_memory_exceeded = false;
    std::size_t state_bytes_used = 0;

    std::size_t widgets_drawn = 0;
    std::size_t plot_points_drawn = 0;
    std::size_t canvas_primitives_drawn = 0;
    std::size_t heatmap_cells_drawn = 0;
    std::size_t image_pixels_drawn = 0;
    std::size_t scene_views_drawn = 0;
    std::size_t scene_points_drawn = 0;
    std::size_t commands_count = 0;
    std::size_t cmd_array_values_max_used = 0;
    std::size_t cmd_buffer_bytes_used = 0;
    std::size_t tensor_values_max_used = 0;
    std::size_t table_rows_max_used = 0;
    std::size_t resource_elements_max_used = 0;
    std::size_t pick_mask_bytes_used = 0;
    std::uint64_t pick_mask_readback_start = 0;
    std::size_t loaded_source_bytes = 0;
    std::uint64_t area_depth_max_used = 0;
    std::uint64_t source_texture_side_max_used = 0;
    std::uint64_t source_texture_texels_max_used = 0;
    std::uint64_t source_scene_points_max_used = 0;
    UiDrawScope draw;
    UiCanvasPath path;

    UiAnimTable anim;
    UiGestureStore gestures;
    std::uint64_t pen_epoch = 0;
    UiLayoutScope layout;

    struct ImplicitHoverRun {
        std::size_t write_index = 0;
        std::optional<UiPickData> base_hovered;
        std::uint64_t base_version = 0;
        std::uint64_t base_hover_seq = 0;
        bool bumped = false;
    };

    const UiFrameInput* active_input = nullptr;
    UiBackend* active_backend = nullptr;
    nlohmann::json working_states = nlohmann::json::object();
    nlohmann::json working_panel_selections = nlohmann::json::object();
    nlohmann::json working_legacy_hovered = nullptr;
    std::map<std::string, UiKeySpaceSnapshot> working_key_spaces;
    std::map<std::string, UiPickData> working_prior_implicit_hovers;
    std::map<std::string, ImplicitHoverRun> active_implicit_hover_runs;
    std::set<std::string> cleared_selection_spaces;
    std::set<std::string> cleared_hover_spaces;
    bool cleared_all_selections = false;
    bool cleared_all_hovers = false;
    std::uint64_t working_picks_global_version = 0;
    std::uint64_t working_picks_next_seq = 0;
    std::vector<UiStateWrite> state_writes;
    std::set<std::string> state_reads;
    std::set<std::string> param_reads;
    std::set<std::string> key_space_reads;
    std::optional<UiPickWrite> pending_pick_write;
    std::vector<UiPickWrite> pending_pick_writes;
    std::optional<UiPickData> pending_hover_pick;
    std::vector<UiHoverWrite> pending_hover_writes;
    std::vector<UiCommandCall> pending_commands;
    std::optional<caliper::LoadStage> pending_scan;
    std::vector<std::string> missing_sources;
    std::vector<std::string> empty_sources;
    std::vector<std::string> nan_sources;

    ~Impl();
    void close();

    void record_missing_source(std::string slot, std::string label = {});
    void record_empty_source(std::string label);
    void record_nan_source(std::string label);
    void record_state_read(const std::string& key) {
        if (state_reads.insert(key).second)
            state_bytes_used += key.size() + sizeof(std::string) + 4 * sizeof(void*);
    }
    void record_param_read(const std::string& key) {
        if (param_reads.insert(key).second)
            state_bytes_used += key.size() + sizeof(std::string) + 4 * sizeof(void*);
    }
    void record_key_space_read(const std::string& space) {
        if (key_space_reads.insert(space).second)
            state_bytes_used += space.size() + sizeof(std::string) + 4 * sizeof(void*);
    }

    std::string resolve_key_space(std::string_view raw, std::string_view fallback = "default") const;
    void apply_local_pick_write(UiPickWrite w);
    void apply_local_hover_write(UiHoverWrite w);
    void ingest_mark_pick(const UiSourceMarkPick& mp, bool selectable = true);
    void ingest_backend_mark_pick(bool selectable = true);

    static Impl* from_state(lua_State* state) {
        return static_cast<Impl*>(lua_callbacks(state)->userdata);
    }

    void require_frame(lua_State* state, bool reserve_text = true);
    void require_outside_explicit_canvas(lua_State* state);
    void before_ui_or_plot_call(lua_State* state);
    void consume_widget(lua_State* state);
    void consume_plot_points(lua_State* state, std::size_t count);
    void consume_canvas_primitives(lua_State* state, std::size_t count = 1);
    void consume_heatmap_cells(lua_State* state, std::size_t count);
    void consume_image_pixels(lua_State* state, std::size_t count);
    void consume_scene_view(lua_State* state);
    void consume_scene_points(lua_State* state, std::size_t count);
    void notify_scene_pre_render();
    void consume_command(lua_State* state);
    void check_guard(lua_State* state, std::uint64_t used, std::uint64_t limit,
                     std::uint64_t& peak, const char* label);
    void consume_guard(lua_State* state, std::size_t count, std::size_t limit,
                       std::size_t& used, const char* label);
    void fail_guard(lua_State* state, const std::string& message);
    void source_image_dims(lua_State* state, const UiRawSource& raw, bool scalar_only,
                           int* w, int* h, int* channels, bool* chw, const char* fn_name);

    void reclaim_if_pressured(lua_State* state, std::size_t upcoming_bytes);

    static void guard_interrupt(lua_State* state, int gc);
    std::size_t frame_native_bytes(bool exact) const;
    void check_host_memory(lua_State* state);
    void reserve_host_bytes(lua_State* state, std::size_t bytes);
    void reserve_plot_markers(lua_State* state, UiPlotSpec& style, std::size_t count, bool scatter);
    void reserve_heatmap_labels(lua_State* state, UiHeatmapOptions& opts, std::size_t cells);
    UiDiagnostic classify_runtime_error(int rc, lua_State* err_state);
};

void register_mark_surface_px(
    UiVm::Impl* self,
    const UiMarkKey& key,
    std::string_view key_space,
    float px,
    float py);
void register_table_funcs(lua_State* L, const char* global_name, const luaL_Reg* funcs);
void push_json_value(lua_State* L, const nlohmann::json& v, int depth = 0, bool freeze = false);
void push_pick_key(lua_State* state, const UiPickKey& k);
bool parse_lua_pick_key(lua_State* state, int idx, UiPickKey* out, const char* err_ctx);
std::vector<UiPickKey> parse_lua_pick_keys_array(lua_State* state, int idx, const char* err_ctx);
void push_pick_data_table_ex(lua_State* state, const UiPickData& p, bool ensure_keys);
void push_pick_data_table(lua_State* state, const UiPickData& p);
void push_canvas_input_table(lua_State* state, const UiCanvasInput& inp, bool include_tex);
void push_scene_input_table(lua_State* state, const UiSceneInput& inp);
void push_canvas_local_pointer_table(lua_State* state, const UiCanvasLocalPointer& lp);
// Implemented in ui_vm_widgets.cpp: registers global `ui` table.
void register_ui_module(lua_State* L);

// ui_vm_graphics.cpp registers the global `plot`, `canvas`, `scene` and `theme` tables.
void register_plot_canvas_theme_modules(lua_State* L);

}  // namespace caliper_ui
