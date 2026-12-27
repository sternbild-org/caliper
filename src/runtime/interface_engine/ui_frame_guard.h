// The frame guard accounts for the resources of one piece and reports limit errors to Luau.
// The VM supplies host memory costs and handles recovery on the piece thread.
#pragma once

#include "runtime/interface_engine/ui_frame.h"

#include "lua.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace caliper_ui {

// The piece thread keeps one guard across the slices of a draw.
// The VM owns the limits and keeps them alive until it destroys the guard.
class UiFrameGuard {
public:
    explicit UiFrameGuard(const UiFrameLimits& limits);

    void clear_counts();
    void reset_accounting();
    void begin_frame(std::uint64_t readback);
    void clear_errors();
    void start_execution();
    void step(lua_State* state);
    void fail(lua_State* state, const std::string& message);
    void require_budget(lua_State* state) const;
    bool take_host_check();
    void defer_host_check();
    void reject_host_memory();
    void record_read(const std::string& key);
    void record_state_bytes(std::size_t bytes);
    void record_source_bytes(std::size_t bytes);

    void consume_widget(lua_State* state);
    void record_plot_points(std::size_t count);
    void consume_canvas_primitives(lua_State* state, std::size_t count);
    void consume_heatmap_cells(lua_State* state, std::size_t count);
    void record_image_pixels(std::size_t count);
    void consume_scene_view(lua_State* state);
    void record_scene_points(std::size_t count);
    void consume_command(lua_State* state);
    void consume_command_array(lua_State* state, std::size_t count);
    void record_command_bytes(std::size_t bytes);
    void consume_tensor_values(lua_State* state, std::size_t count);
    void consume_table_rows(lua_State* state, std::size_t count);
    void consume_elements(lua_State* state, std::size_t count, const char* label);
    void consume_mask_bytes(lua_State* state, std::size_t count);
    void check_area_depth(lua_State* state, std::uint64_t depth);
    void check_texture(lua_State* state, std::uint64_t side, std::uint64_t texels);
    void check_scene_points(lua_State* state, std::uint64_t count);
    void check_mask_bytes(std::uint64_t readback);
    void copy_counts(UiFrameResult& out) const;
    void report(UiFrameResult& out, std::uint64_t readback, std::size_t anim_channels) const;

    bool exceeded() const { return limits_exceeded; }
    const std::string& error() const { return limits_error_msg; }
    bool host_exceeded() const { return host_memory_exceeded; }
    std::size_t state_bytes() const { return state_bytes_used; }
    std::size_t source_bytes() const { return loaded_source_bytes; }
    std::size_t command_bytes() const { return counts.cmd_buffer_bytes_used; }

private:
    struct Counts {
        std::size_t commands_count = 0;
        std::size_t cmd_array_values_max_used = 0;
        std::size_t cmd_buffer_bytes_used = 0;
        std::size_t tensor_values_max_used = 0;
        std::size_t table_rows_max_used = 0;
        std::size_t resource_elements_max_used = 0;
        std::size_t heatmap_cells_drawn = 0;
        std::size_t image_pixels_drawn = 0;
        std::size_t scene_views_drawn = 0;
        std::size_t scene_points_drawn = 0;
    };

    void consume(lua_State* state, std::size_t count, std::size_t limit, std::size_t& used, const char* label);
    void check(lua_State* state, std::uint64_t used, std::uint64_t limit, std::uint64_t& peak, const char* label);
    std::uint64_t mask_bytes(std::uint64_t readback) const;

    const UiFrameLimits& limits;
    std::uint64_t synchronous_steps = 0;
    bool limits_exceeded = false;
    std::string limits_error_msg;
    // The frame host memory guard covers the native memory that one frame allocates.
    bool host_check_pending = false;
    bool host_memory_exceeded = false;
    std::size_t state_bytes_used = 0;

    Counts counts;
    std::size_t widgets_drawn = 0;
    std::size_t plot_points_drawn = 0;
    std::size_t canvas_primitives_drawn = 0;
    std::size_t pick_mask_bytes_used = 0;
    std::uint64_t pick_mask_readback_start = 0;
    std::size_t loaded_source_bytes = 0;
    std::uint64_t area_depth_max_used = 0;
    std::uint64_t source_texture_side_max_used = 0;
    std::uint64_t source_texture_texels_max_used = 0;
    std::uint64_t source_scene_points_max_used = 0;
};

}  // namespace caliper_ui
