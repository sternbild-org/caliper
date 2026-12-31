// UiVm::Impl holds the Luau state and frame data for one UI piece.
// The frame thread or live worker owns the VM and its Luau handles.
// The VM borrows the input and backend across all slices of one draw.
#pragma once

#include "protocol/base/load_log.h"
#include "runtime/interface_engine/ui_anim.h"
#include "runtime/interface_engine/ui_canvas_path.h"
#include "runtime/interface_engine/ui_cmd_library.h"
#include "runtime/interface_engine/ui_cursor_library.h"
#include "runtime/interface_engine/ui_draw_scope.h"
#include "runtime/interface_engine/ui_frame_guard.h"
#include "runtime/interface_engine/ui_image_raster.h"
#include "runtime/interface_engine/ui_layout_scope.h"
#include "runtime/interface_engine/ui_number_format.h"
#include "runtime/interface_engine/ui_pick_writes.h"
#include "runtime/interface_engine/ui_audio_vm.h"
#include "runtime/interface_engine/ui_state_library.h"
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

inline constexpr char kDrawContextError[] = "UI piece host API may only be called inside draw(ctx)";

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
    UiFrameGuard guard{limits};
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
    UiDrawScope draw;
    UiCanvasPath path;

    UiAnimTable anim;
    UiGestureStore gestures;
    std::uint64_t pen_epoch = 0;
    UiLayoutScope layout;

    const UiFrameInput* active_input = nullptr;
    UiBackend* active_backend = nullptr;
    UiStateLibrary states;
    UiPickWrites picks;
    std::set<std::string> param_reads;
    std::set<std::string> key_space_reads;
    UiCmdLibrary commands;
    std::optional<caliper::LoadStage> pending_scan;
    std::vector<std::string> missing_sources;
    std::vector<std::string> empty_sources;
    std::vector<std::string> nan_sources;

    ~Impl();
    void close();
    void reset_frame();

    void record_missing_source(std::string slot, std::string label = {});
    void record_empty_source(std::string label);
    void record_nan_source(std::string label);
    void record_param_read(const std::string& key) {
        if (param_reads.insert(key).second)
            guard.record_read(key);
    }
    void record_key_space_read(const std::string& space) {
        if (key_space_reads.insert(space).second)
            guard.record_read(space);
    }

    std::string resolve_key_space(std::string_view raw, std::string_view fallback = "default") const;
    void ingest_mark_pick(const UiSourceMarkPick& mp, bool selectable = true);
    void ingest_backend_mark_pick(bool selectable = true);

    static Impl* from_state(lua_State* state) {
        return static_cast<Impl*>(lua_callbacks(state)->userdata);
    }

    void require_frame(lua_State* state, bool reserve_text = true);
    void require_outside_explicit_canvas(lua_State* state);
    void request_scan(caliper::LoadStage stage);
    void before_ui_or_plot_call(lua_State* state);
    void consume_plot_points(lua_State* state, std::size_t count);
    void consume_image_pixels(lua_State* state, std::size_t count);
    void consume_scene_points(lua_State* state, std::size_t count);
    void notify_scene_pre_render();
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

}  // namespace caliper_ui
