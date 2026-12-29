// A caught Luau error leaves the budget failure in effect until recovery.
#include "runtime/interface_engine/ui_frame_guard.h"
#include "core/command_keys.gen.h"

#include "lualib.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace caliper_ui {
namespace {

// Synchronous tools and controls have no opportunity to service Stop.
constexpr std::uint64_t synchronous_limit = 16000000;

}  // namespace

namespace cmd = caliper_builder::cmd;

UiFrameGuard::UiFrameGuard(const UiFrameLimits& limits) : limits(limits) {}

void UiFrameGuard::clear_counts() {
    counts = {};
}

void UiFrameGuard::reset_accounting() {
    clear_errors();
    state_bytes_used = 0;
}

void UiFrameGuard::begin_frame(std::uint64_t readback) {
    pick_mask_readback_start = readback;
    reset_accounting();
    counts = {};
    widgets_drawn = 0;
    plot_points_drawn = 0;
    canvas_primitives_drawn = 0;
    pick_mask_bytes_used = 0;
    area_depth_max_used = 0;
    source_texture_side_max_used = 0;
    source_texture_texels_max_used = 0;
    source_scene_points_max_used = 0;
}

void UiFrameGuard::clear_errors() {
    limits_exceeded = false;
    limits_error_msg.clear();
    host_check_pending = false;
    host_memory_exceeded = false;
}

void UiFrameGuard::start_execution() {
    synchronous_steps = 0;
}

void UiFrameGuard::step(lua_State* state) {
    if (++synchronous_steps > synchronous_limit)
        fail(state, "Synchronous UI piece exceeded its step limit.");
}

void UiFrameGuard::fail(lua_State* state, const std::string& message) {
    limits_exceeded = true;
    limits_error_msg = message;
    luaL_error(state, "%s", limits_error_msg.c_str());
}

void UiFrameGuard::require_budget(lua_State* state) const {
    if (limits_exceeded)
        luaL_error(state, "%s", limits_error_msg.c_str());
}

bool UiFrameGuard::take_host_check() {
    return std::exchange(host_check_pending, false);
}

void UiFrameGuard::defer_host_check() {
    host_check_pending = true;
}

void UiFrameGuard::reject_host_memory() {
    host_memory_exceeded = true;
}

void UiFrameGuard::record_read(const std::string& key) {
    // A read inserts a key into a set with a tree node for each distinct key.
    state_bytes_used += key.size() + sizeof(std::string) + 4 * sizeof(void*);
}

void UiFrameGuard::record_state_bytes(std::size_t bytes) {
    state_bytes_used += bytes;
}

void UiFrameGuard::record_source_bytes(std::size_t bytes) {
    loaded_source_bytes = bytes;
}

void UiFrameGuard::consume_widget(lua_State* state) {
    require_budget(state);
    ++widgets_drawn;
}

void UiFrameGuard::record_plot_points(std::size_t count) {
    plot_points_drawn += count;
}

void UiFrameGuard::consume_canvas_primitives(lua_State* state, std::size_t count) {
    require_budget(state);
    canvas_primitives_drawn += count;
}

void UiFrameGuard::consume_heatmap_cells(lua_State* state, std::size_t count) {
    require_budget(state);
    counts.heatmap_cells_drawn += count;
}

void UiFrameGuard::record_image_pixels(std::size_t count) {
    counts.image_pixels_drawn += count;
}

void UiFrameGuard::consume_scene_view(lua_State* state) {
    require_budget(state);
    if (counts.scene_views_drawn >= limits.max_scene_views) {
        fail(state, "UI piece exceeded per-frame scene view limit (" +
            std::to_string(limits.max_scene_views) + ").");
    }
    ++counts.scene_views_drawn;
}

void UiFrameGuard::record_scene_points(std::size_t count) {
    counts.scene_points_drawn += count;
}

void UiFrameGuard::consume_command(lua_State* state) {
    require_budget(state);
    if (counts.commands_count >= limits.max_commands) {
        fail(state, "UI piece exceeded maximum outbound commands per frame (" +
            std::to_string(limits.max_commands) + ")");
    }
    ++counts.commands_count;
}

void UiFrameGuard::consume_command_array(lua_State* state, std::size_t count) {
    consume(state, count, limits.max_cmd_array_values, counts.cmd_array_values_max_used, "command array values");
}

void UiFrameGuard::record_command_bytes(std::size_t bytes) {
    counts.cmd_buffer_bytes_used = std::max(counts.cmd_buffer_bytes_used, bytes);
}

void UiFrameGuard::consume_tensor_values(lua_State* state, std::size_t count) {
    consume(state, count, limits.max_tensor_values, counts.tensor_values_max_used, "tensor values");
}

void UiFrameGuard::consume_table_rows(lua_State* state, std::size_t count) {
    consume(state, count, limits.max_table_rows, counts.table_rows_max_used, "table rows");
}

void UiFrameGuard::consume_elements(lua_State* state, std::size_t count, const char* label) {
    consume(state, count, limits.max_resource_elements, counts.resource_elements_max_used, label);
}

void UiFrameGuard::consume_mask_bytes(lua_State* state, std::size_t count) {
    consume(state, count, limits.max_pick_mask_bytes, pick_mask_bytes_used, "pick mask bytes");
}

void UiFrameGuard::check_area_depth(lua_State* state, std::uint64_t depth) {
    check(state, depth, limits.max_area_depth, area_depth_max_used, "ui.area nesting depth");
}

void UiFrameGuard::check_texture(lua_State* state, std::uint64_t side, std::uint64_t texels) {
    check(state, side, limits.max_source_texture_side, source_texture_side_max_used, "source texture side");
    check(state, source_texture_texels_max_used + texels, limits.max_source_texture_texels,
          source_texture_texels_max_used, "source texture texels");
}

void UiFrameGuard::check_scene_points(lua_State* state, std::uint64_t count) {
    check(state, source_scene_points_max_used + count, limits.max_source_scene_points,
          source_scene_points_max_used, "source scene points");
}

void UiFrameGuard::check_mask_bytes(std::uint64_t readback) {
    if (mask_bytes(readback) <= limits.max_pick_mask_bytes)
        return;
    limits_exceeded = true;
    limits_error_msg = "Pick mask bytes exceeded the per-frame limit.";
}

void UiFrameGuard::copy_counts(UiFrameResult& out) const {
    out.widgets_drawn = widgets_drawn;
    out.plot_points_drawn = plot_points_drawn;
    out.canvas_primitives_drawn = canvas_primitives_drawn;
    out.heatmap_cells_drawn = counts.heatmap_cells_drawn;
    out.image_pixels_drawn = counts.image_pixels_drawn;
    out.scene_views_drawn = counts.scene_views_drawn;
    out.scene_points_drawn = counts.scene_points_drawn;
    out.tensor_values_max_used = counts.tensor_values_max_used;
    out.table_rows_max_used = counts.table_rows_max_used;
    out.resource_elements_max_used = counts.resource_elements_max_used;
    out.cmd_array_values_max_used = counts.cmd_array_values_max_used;
    out.cmd_buffer_bytes_used = counts.cmd_buffer_bytes_used;
}

void UiFrameGuard::report(UiFrameResult& out, std::uint64_t readback, std::size_t anim_channels) const {
    auto rec = [&](const char* key, std::uint64_t used, std::uint64_t limit) {
        const double ratio = limit > 0 ? static_cast<double>(used) / static_cast<double>(limit) : 0.0;
        out.guard_usage[key] = UiGuardEntry{used, limit, ratio};
    };
    rec(cmd::GuardUsage::kMemoryBytes, out.peak_memory_bytes, limits.max_memory_bytes);
    rec(cmd::GuardUsage::kFrameHostBytes, out.frame_host_bytes, limits.max_frame_host_bytes);
    rec(cmd::GuardUsage::kSourceBytes, loaded_source_bytes, limits.max_source_bytes);
    rec(cmd::GuardUsage::kSceneViews, out.scene_views_drawn, limits.max_scene_views);
    rec(cmd::GuardUsage::kTensorValues, out.tensor_values_max_used, limits.max_tensor_values);
    rec(cmd::GuardUsage::kTableRows, out.table_rows_max_used, limits.max_table_rows);
    rec(cmd::GuardUsage::kResourceElements, out.resource_elements_max_used, limits.max_resource_elements);
    rec(cmd::GuardUsage::kPickMaskBytes, mask_bytes(readback), limits.max_pick_mask_bytes);
    rec(cmd::GuardUsage::kCommands, counts.commands_count, limits.max_commands);
    rec(cmd::GuardUsage::kCmdArrayValues, out.cmd_array_values_max_used, limits.max_cmd_array_values);
    rec(cmd::GuardUsage::kCmdBufferBytes, out.cmd_buffer_bytes_used, limits.max_cmd_buffer_bytes);
    rec(cmd::GuardUsage::kAnimChannels, anim_channels, limits.max_anim_channels);
    rec(cmd::GuardUsage::kAreaDepth, area_depth_max_used, limits.max_area_depth);
    rec(cmd::GuardUsage::kSourceTextureSide, source_texture_side_max_used, limits.max_source_texture_side);
    rec(cmd::GuardUsage::kSourceTextureTexels, source_texture_texels_max_used, limits.max_source_texture_texels);
    rec(cmd::GuardUsage::kSourceScenePoints, source_scene_points_max_used, limits.max_source_scene_points);
}

void UiFrameGuard::consume(lua_State* state, std::size_t count, std::size_t limit,
                           std::size_t& used, const char* label) {
    require_budget(state);
    used = count > std::numeric_limits<std::size_t>::max() - used
        ? std::numeric_limits<std::size_t>::max() : used + count;
    if (used > limit)
        fail(state, std::string(label) + " exceeded maximum " + std::to_string(limit));
}

void UiFrameGuard::check(
    lua_State* state, std::uint64_t used, std::uint64_t limit,
    std::uint64_t& peak, const char* label) {
    peak = std::max(peak, used);
    if (used <= limit)
        return;
    fail(state, std::string(label) + " exceeded maximum " + std::to_string(limit));
}

std::uint64_t UiFrameGuard::mask_bytes(std::uint64_t readback) const {
    return pick_mask_bytes_used + readback - pick_mask_readback_start;
}

}  // namespace caliper_ui
