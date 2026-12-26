// The frame owner supplies sources and receives writes and diagnostics.
// Borrowed data stays valid for the call on the frame thread or the live piece worker.
#pragma once

#include "core/source_gate.h"
#include "runtime/draw/pick_mask.h"
#include "runtime/interface_engine/ui_limits.h"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace caliper_ui {

struct UiDiagnostic {
    std::string code;      // empty when ok; otherwise a caliper_codes::k* constant
    std::string message;
    int line = 0;          // 1-based line number (0 when unknown)
    int column = 0;        // 1-based column number (0 when unknown)

    bool ok() const { return code.empty(); }
};

enum class UiLinkReadKind { state, hover, selection, cursor, source, param };

struct UiSeriesData {
    std::vector<double> x;
    std::vector<double> y;
};

struct UiTensorData {
    std::vector<std::int64_t> shape;
    std::string dtype;
    std::vector<double> values;
    bool truncated = false;
    std::uint64_t generation = 0;
    std::vector<double> steps;
};

struct UiTableData {
    std::vector<std::string> columns;
    nlohmann::json rows = nlohmann::json::array();
    std::uint64_t total_rows = 0;
    bool truncated = false;
};

struct UiResourceData {
    std::int64_t step = 0;
    std::uint32_t count = 0;
    std::uint32_t stride = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::string> fields;
    nlohmann::json values = nlohmann::json::array();
    bool truncated = false;
    // The number of packed values for each field. Zero marks a field absent from a row.
    std::vector<std::uint32_t> field_components = {};
};

enum class UiRawDType : std::uint8_t {
    u8,
    i8,
    u16,
    i16,
    u32,
    i32,
    u64,
    i64,
    f16,
    f32,
    f64,
    boolean,
};

// Zero-Luau-copy source view passed straight from host tensor/resource/table storage
// to C++ GPU view bindings without entering the Luau VM heap.
struct UiRawSource {
    std::string source_id;
    std::int64_t step = 0;
    std::uint64_t serial = 0;
    UiRawDType dtype = UiRawDType::f32;
    std::vector<std::int64_t> shape;
    const std::uint8_t* data = nullptr;
    std::size_t byte_len = 0;
    std::uint32_t row_stride = 0;
    std::vector<std::string> column_names;
    std::vector<std::uint32_t> field_offsets;
    std::vector<UiRawDType> field_dtypes;
    const nlohmann::json* table_rows = nullptr;
    void* external_texture = nullptr;
    std::shared_ptr<const void> owner;
};

using UiSourceResolver = std::function<bool(std::string_view slot, UiRawSource* out)>;

struct UiStateWrite {
    std::string id;
    nlohmann::json value;
};

struct UiPickKey {
    enum class Kind : std::uint8_t { None, Int, Number, String };
    Kind kind = Kind::None;
    std::int64_t int_value = 0;
    double num_value = 0.0;
    std::string str_value;

    bool empty() const { return kind == Kind::None; }
    bool is_int() const { return kind == Kind::Int; }
    bool is_number() const { return kind == Kind::Int || kind == Kind::Number; }
    bool is_string() const { return kind == Kind::String; }

    static UiPickKey from_int(std::int64_t v) {
        UiPickKey k;
        k.kind = Kind::Int;
        k.int_value = v;
        k.num_value = static_cast<double>(v);
        return k;
    }
    static UiPickKey from_double(double v);
    static UiPickKey from_string(std::string s) {
        UiPickKey k;
        k.kind = Kind::String;
        k.str_value = std::move(s);
        return k;
    }
    static UiPickKey from_json(const nlohmann::json& j);
    nlohmann::json to_json() const;
    std::optional<std::int64_t> as_int() const {
        if (kind == Kind::Int)
            return int_value;
        return std::nullopt;
    }

    bool operator==(const UiPickKey& o) const;
    bool operator!=(const UiPickKey& o) const { return !(*this == o); }
    bool operator<(const UiPickKey& o) const;
};

struct UiPickData {
    std::optional<UiPickKey> key;
    std::vector<UiPickKey> keys;
    std::optional<std::string> panel;
    std::uint64_t version = 0;
    std::optional<std::string> entity;
    std::optional<std::string> space;
    std::optional<std::int64_t> index;
    std::optional<std::int64_t> row_id;
    std::optional<std::int64_t> row;
    std::optional<std::int64_t> column;
    std::optional<double> x;
    std::optional<double> y;
    std::optional<double> z;
    std::optional<double> value;
    std::optional<std::int64_t> step;
    std::optional<std::string> annotation;
    std::optional<std::string> program;
    std::optional<std::int64_t> item;
    std::map<std::string, double> fields;
    bool gpu_origin = false;  // Metadata from an ID readback cannot replace the newer GPU mask.
};

struct UiKeySpaceSnapshot {
    std::optional<UiPickData> hovered;
    std::optional<UiPickData> selection;
    std::uint64_t version = 0;
    std::uint64_t hover_seq = 0;
    std::uint64_t selection_seq = 0;
    std::shared_ptr<const caliper_pick::MaskSnapshot> mask;
    bool hover_gpu = false, selection_gpu = false;

    bool is_key_hovered(const UiPickKey& k) const;
    bool is_key_selected(const UiPickKey& k) const;
    bool mask_selection_differs(const UiPickData& pick) const;
    bool mask_hover_differs(const UiPickData& pick) const;
};

struct UiPickWrite {
    bool clear = false;
    nlohmann::json fields = nlohmann::json::object();
    std::string space;
    bool gpu_origin = false;
};

struct UiHoverWrite {
    bool clear = false;
    std::string space;
    std::optional<UiPickData> pick;
    bool explicit_write = false;
};

struct UiCursorInfo {
    std::int64_t step = 0;
    std::int64_t first = 0;
    std::int64_t latest = 0;
    bool live = true;
    bool playing = false;
    double speed = 10.0;
    bool has_history = false;
    std::vector<std::int64_t> steps;
};

struct UiCursorWrite {
    enum class Kind { set, step_delta };
    Kind kind = Kind::set;
    std::optional<std::int64_t> step;
    std::optional<bool> live;
    std::optional<bool> playing;
    std::optional<double> speed;
    std::int64_t delta = 0;
};

struct UiAudioClipMeta {
    std::uint32_t sample_rate = 0;
    std::uint32_t channels = 0;
    std::uint64_t frames = 0;
    double duration_s = 0.0;
    // The source, step and generation of the clip that a sliced draw can control.
    std::string key;
};

struct UiAudioInfo {
    bool enabled = false;
    bool playing = false;
    double position_s = 0.0;
    std::string active_source;
    std::map<std::string, UiAudioClipMeta> clips;
};

struct UiAudioAction {
    enum class Kind { play, pause, seek };
    Kind kind = Kind::play;
    std::string source;
    double seconds = 0.0;
};

struct UiCommandCall {
    std::string name;
    nlohmann::json args = nlohmann::json::object();
    std::map<std::string, std::shared_ptr<const std::vector<std::uint8_t>>> buffers;
    std::string evaluation_id;
    std::string parent_evaluation;
    std::string evaluation_run;
};

struct UiFrameLimits {
    std::size_t max_source_bytes = limits::kSourceBytesMax;
    std::size_t max_memory_bytes = limits::kMemoryBytesMax;
    std::size_t max_frame_host_bytes = limits::kFrameHostBytesMax;
    double quality_frame_ms = limits::kQualityFrameMs;
    std::size_t max_commands = limits::kCommandsPerFrameMax;
    std::size_t max_cmd_array_values = limits::kCmdArrayValuesMax;
    std::size_t max_cmd_buffer_bytes = limits::kCmdBufferBytesMax;
    std::size_t max_tensor_values = limits::kTensorValuesMax;
    std::size_t max_table_rows = limits::kTableRowsMax;
    std::size_t max_resource_elements = limits::kResourceElementsMax;
    std::size_t max_pick_mask_bytes = limits::kPickMaskBytesMax;
    std::size_t max_scene_views = limits::kSceneViewsMax;
    std::size_t max_anim_channels = limits::kAnimChannelsMax;
    std::size_t max_area_depth = limits::kAreaDepthMax;
    std::size_t max_source_texture_side = limits::kSourceTextureSideMax;
    std::size_t max_source_texture_texels = limits::kSourceTextureTexelsMax;
    std::size_t max_source_scene_points = limits::kSourceScenePointsMax;
};

struct UiFrameInput {
    std::vector<caliper::BoundSource> bound_sources;
    std::uint64_t source_revision = 0;
    std::string panel_id;
    float width = 0.0f;
    float height = 0.0f;
    float dt = 1.0f / 60.0f;
    std::uint64_t frame = 0;
    std::optional<std::int64_t> step;
    bool viewer_only = false;
    // The one command that cmd.run gives to the host in spite of viewer_only: the host of a page takes the pen input of
    // its pad itself. Empty for each other panel.
    std::string page_command;
    bool can_evaluate = true;
    // This window cannot evaluate, and the app window evaluates for it (caliper_builder::PageFrame::app_evaluates).
    bool app_evaluates = false;
    // The run state words of run.state, or none when no run is attached.
    std::optional<std::string> run_state;
    std::string run;
    // The host chrome shows the held mark in the panel's title strip; otherwise the panel draws it.
    bool held_mark_in_chrome = false;
    // The cursor of a browser page while the snapshot for it is on its way. `cursor` belongs to the snapshot that
    // supplies the sources, thus a script reads one step. A slider keeps the value that the person gave it.
    std::optional<UiCursorInfo> page_cursor;
    // Visible peers on the shared browser page. A standalone view uses its RAF deadline alone.
    std::size_t browser_panels = 0;
    bool flush_padding = false;
    bool control_chrome = false;
    std::function<void()> plot_overlay_hook;
    std::function<bool(float x0, float y0, float x1, float y1)> scene_delegate_hook;
    nlohmann::json props = nullptr;
    nlohmann::json states = nlohmann::json::object();
    std::map<std::string, double> params;
    std::map<std::string, UiSeriesData> series;
    std::map<std::string, UiTensorData> tensors;
    std::map<std::string, UiTableData> tables;
    std::map<std::string, UiResourceData> resources;
    std::map<std::string, UiRawSource> raw_sources;
    std::map<std::string, std::string> slot_to_source;
    UiSourceResolver source_resolver;
    std::function<void(std::string_view)> source_read;
    nlohmann::json selections = nlohmann::json::object();
    nlohmann::json hovered = nullptr;
    std::map<std::string, UiKeySpaceSnapshot> key_spaces;
    // Previous-frame implicit hovers owned by this panel, omitted from key_spaces[*].hovered
    // to prevent stale same-panel highlights while preserving exact version diffing.
    std::map<std::string, UiPickData> prior_implicit_hovers;
    std::uint64_t picks_global_version = 0;
    std::uint64_t picks_next_seq = 0;
    UiCursorInfo cursor;
    UiAudioInfo audio;
};

// Resolves a zero-Luau-copy raw source slot from UiFrameInput.
bool resolve_ui_raw_source(const UiFrameInput& input, std::string_view slot, UiRawSource* out);
std::size_t ui_raw_dtype_size(UiRawDType dtype);
bool ui_raw_dtype_is_float(UiRawDType dtype);
double ui_raw_read_scalar(const std::uint8_t* ptr, UiRawDType dtype);
bool parse_ui_source_image_dims(
    const UiRawSource& src,
    bool scalar_only,
    int* out_w,
    int* out_h,
    int* out_channels,
    bool* out_chw,
    std::string* out_err = nullptr,
    std::uint64_t* out_side = nullptr,
    std::uint64_t* out_texels = nullptr);

// Converts a structured UiPickData record to/from JSON fields for UiPickWrite / hover payloads.
nlohmann::json ui_pick_data_to_json(const UiPickData& pick);
UiPickData ui_pick_data_from_json(const nlohmann::json& obj);
void normalize_ui_pick_data(UiPickData& pick, std::string_view fallback_space = "default");

struct UiGuardEntry {
    std::uint64_t used = 0;
    std::uint64_t limit = 0;
    double ratio = 0.0;
};

struct UiFrameResult {
    std::optional<caliper::LoadStage> scan;
    UiDiagnostic error;
    std::vector<UiStateWrite> state_writes;
    std::set<std::string> state_reads;
    std::set<std::string> param_reads;
    std::set<std::string> key_space_reads;
    std::optional<UiPickWrite> pick_write;
    std::vector<UiPickWrite> pick_writes;
    std::optional<UiPickData> hover_pick;
    std::vector<UiHoverWrite> hover_writes;
    std::vector<UiCursorWrite> cursor_writes;
    std::vector<UiAudioAction> audio_actions;
    // Outbound commands queued by cmd.run(name, args?). With input.viewer_only it has only input.page_command.
    std::vector<UiCommandCall> commands;
    std::size_t commands_queued = 0;
    std::size_t cmd_array_values_max_used = 0;
    std::size_t cmd_buffer_bytes_used = 0;
    std::size_t memory_bytes = 0;
    std::size_t peak_memory_bytes = 0;
    std::size_t widgets_drawn = 0;
    std::size_t plot_points_drawn = 0;
    std::size_t canvas_primitives_drawn = 0;
    std::size_t heatmap_cells_drawn = 0;
    std::size_t image_pixels_drawn = 0;
    std::size_t scene_views_drawn = 0;
    std::size_t scene_points_drawn = 0;
    std::size_t tensor_values_max_used = 0;
    std::size_t table_rows_max_used = 0;
    std::size_t resource_elements_max_used = 0;
    double frame_ms = 0.0;
    std::size_t frame_host_bytes = 0;
    bool anim_settled = true;
    bool slow_frame = false;
    std::map<std::string, UiGuardEntry> guard_usage;
    std::vector<std::string> missing_sources;
    std::vector<std::string> empty_sources;
    std::vector<std::string> nan_sources;
    bool ok() const { return error.ok(); }
};

}  // namespace caliper_ui
