"""Bind the independent copies from the inventory after migrate_durations.py."""

import sys
import tomllib
from pathlib import Path

import migrate_durations as m


def same(file, **keys):
    rows = tomllib.loads(m.registry)["limit"]
    for name, key in keys.items():
        value = rows[key]["value"]
        m.bind(file, key, value, "", f"{name} = [{value}]")


def sdk():
    f = "sdk/python/caliper/_controls_types.py"
    same(
        f,
        NAME_MAX="wire_name_max",
        MAX_PARAMS="wire_max_params",
        MAX_ACTIONS="wire_max_actions",
        MAX_CHOICES="wire_max_choices",
        TEXT_MAX="wire_text_max",
        PARAM_TEXT_MAX="wire_param_text_max",
        MAX_ITEM_SPACES="wire_max_item_spaces",
        MAX_SELECTION="wire_max_event_indices",
        MAX_DETAIL_ITEMS="wire_max_detail_items",
        MAX_DETAIL_FIELDS="wire_max_detail_fields",
        DETAIL_TEXT_MAX="wire_detail_text_max",
        MAX_POINTS_LISTED="program_max_points_listed",
        MAX_INTERVENTIONS="program_max_interventions",
        POINT_MAX="program_point_max",
    )
    m.bind(f, "wire_max_meta_bytes", 1 << 20, "", "MAX_META_BYTES = [1 << 20]")
    f = "sdk/python/caliper/_dataview.py"
    same(
        f,
        DEFAULT_MAX_EXTENT="wire_default_max_extent",
        LIMIT_MAX_EXTENT="wire_limit_max_extent",
        NAME_MAX="wire_name_max",
        MAX_SOURCES="wire_max_sources",
        MAX_DIMS="wire_max_dims",
    )
    m.bind(f, "wire_default_max_points", 100000, "", "DEFAULT_MAX_POINTS = [100_000]")
    m.bind(f, "wire_limit_max_points", 1000000, "", "LIMIT_MAX_POINTS = [1_000_000]")
    f = "sdk/python/caliper/_programs_types.py"
    same(
        f,
        PIECE_PASSES_MAX="piece_max_derive_passes",
        PIECE_RESOURCES_MAX="wire_resource_max_count",
        PIECE_FIELDS_MAX="piece_max_fields",
        PIECE_COUNT_MAX="piece_buffer_count_max",
        PIECE_SIDE_MAX="wire_resource_side_max",
        WORKGROUPS_MAX="program_workgroups_max",
    )
    f = "sdk/python/caliper/_programs.py"
    same(
        f,
        EVERY_MAX="program_every_max",
        INPUTS_MAX="program_max_inputs",
        PARAMS_MAX="program_params_max",
    )
    m.bind(f, "program_time_ms_max", 50, "", "TIME_MS_MIN, [50.0]")
    m.change(
        f,
        "MS_MIN, _limits.PROGRAM_TIME_MS_MAX",
        "MS_MIN, float(_limits.PROGRAM_TIME_MS_MAX)",
    )
    m.bind(f, "program_default_memory_mb", 64, "", "MEMORY_MB_MAX = [64], 512")
    m.bind(f, "program_memory_mb_max", 512, "", "PROGRAM_DEFAULT_MEMORY_MB, [512]")
    m.change(
        f, "_OUTPUT_BYTES_MAX = 64 << 20", "_OUTPUT_BYTES_MAX = MEMORY_MB_DEFAULT << 20"
    )
    m.bind(
        f,
        "wire_resource_version_max_bytes",
        128 << 20,
        "",
        "PUBLISHED_RESOURCE_MAX = [128 << 20]",
    )
    m.bind(
        f,
        "wire_resource_texture_version_max_bytes",
        256 << 20,
        "",
        "PUBLISHED_TEXTURE_MAX = [256 << 20]",
    )
    budget = '    { file = "src/compute/programs/piece.h", field = "floor_bytes" },'
    assert m.registry.count(budget) == 1
    m.registry = m.registry.replace(
        budget, budget + '\n    { file = "' + f + '", field = "floor_bytes" },'
    )
    m.change(
        f,
        "PUBLISHED_BYTES_MAX = 512 << 20",
        "PUBLISHED_BYTES_MAX = _limits.HISTORY_RESOURCE_BUDGET_FLOOR_BYTES",
    )
    m.discard_patterns(
        "^PART_BYTES =",
        "^RESOURCE_BACKLOG_BYTES =",
        "^constexpr size_t kResourcePartBytes =",
    )
    m.bind(
        f,
        "resource_part_bytes",
        8 << 20,
        "Bytes in one part of a published piece resource.",
        "PART_BYTES = [8 << 20]",
        reason="Caliper Net 3.2. A 256 MiB texture fits in the 32 parts of wire_resource_max_parts.",
        kind="input_safety",
    )
    m.bind(
        "sdk/cpp/src/scene_packer.cpp",
        "resource_part_bytes",
        8 << 20,
        "",
        "kResourcePartBytes = [size_t(8) << 20];",
    )
    m.bind(
        f,
        "resource_backlog_overhead",
        64 << 10,
        "Bytes for other messages beside a queued resource part.",
        "PART_BYTES + ([64 << 10])",
        reason=m.FRAME,
        kind="tuning",
    )
    m.bind(
        "sdk/python/caliper/_memory_pressure.py",
        "pressure_sample_age_s",
        0.25,
        "Age in seconds before the next memory pressure sample.",
        "max_age: float = [0.25]",
        reason=m.FRAME,
    )
    same("sdk/cpp/include/caliper/caliper.hpp", kViewNameMaxBytes="wire_name_max")
    same("web/src/protocol/frame.ts", MAX_STATS="wire_max_stats")
    same("web/src/protocol/controls.ts", MAX_SHAPE_DIMS="wire_max_dims")
    m.bind(
        "web/wasm/src/net_source.h",
        "wire_default_rate_hz",
        60,
        "",
        "max_rate = [60.0];",
    )


def sizes(file, base, rows, reason=m.FRAME):
    for key, name, value, summary in rows:
        m.bind(
            file,
            base + key,
            value,
            summary,
            f"{name} = [{value}]",
            reason=reason,
            kind="input_safety",
        )


def graphics():
    webgpu = "W3C WebGPU, Limits, default value of "
    adapter = "src/compute/gfx/webgpu_backend.h"
    host = "src/compute/gfx/gfx.h"
    for file in (adapter, host):
        same(
            file,
            max_bind_groups="gfx_max_bind_groups",
            max_vertex_buffers="gfx_max_vertex_buffers",
            min_uniform_buffer_offset_alignment="gfx_uniform_align_bytes",
            max_storage_buffers_in_vertex_stage="wgsl_stage_storage_buffers_max",
        )
        for name, value, spec in (
            ("max_texture_dimension_2d", 8192, "maxTextureDimension2D"),
            (
                "max_dynamic_uniform_buffers",
                8,
                "maxDynamicUniformBuffersPerPipelineLayout",
            ),
            ("max_uniform_buffer_binding_size", 65536, "maxUniformBufferBindingSize"),
            (
                "max_storage_buffer_binding_size",
                134217728,
                "maxStorageBufferBindingSize",
            ),
            ("max_buffer_size", 268435456, "maxBufferSize"),
            (
                "min_storage_buffer_offset_alignment",
                256,
                "minStorageBufferOffsetAlignment",
            ),
            ("max_vertex_attributes", 16, "maxVertexAttributes"),
            ("max_vertex_stride", 2048, "maxVertexBufferArrayStride"),
            ("max_color_attachments", 8, "maxColorAttachments"),
        ):
            m.bind(
                file,
                "webgpu_" + name,
                value,
                f"Adapter default for {spec}.",
                f"{name} = [{value}]",
                reason=webgpu + spec + ".",
                kind="input_safety",
            )
    same(
        adapter,
        max_storage_buffers_per_stage="wgsl_stage_storage_buffers_max",
        max_invocations_="wgsl_workgroup_invocations_max",
    )
    for axis, value in zip("xyz", (256, 256, 64)):
        key = "webgpu_group_" + axis
        m.register(
            key,
            value,
            f"Compute group size on the {axis} axis.",
            webgpu + "maxComputeWorkgroupSize" + axis.upper() + ".",
            [adapter],
            "input_safety",
        )
    m.change(
        adapter,
        "max_group_[3] = {256, 256, 64}",
        "max_group_[3] = {"
        + ", ".join(m.reference(adapter, "webgpu_group_" + axis) for axis in "xyz")
        + "}",
    )
    sizes(
        host,
        "gfx_",
        (
            (
                "bindings_per_group",
                "kMaxBindingsPerGroup",
                8,
                "Binding slots in a group.",
            ),
            (
                "dynamic_offsets",
                "kMaxDynamicOffsets",
                4,
                "Dynamic offsets on a draw or dispatch.",
            ),
            (
                "attributes_per_buffer",
                "kMaxAttributesPerBuffer",
                4,
                "Vertex attributes in one graphics buffer.",
            ),
            (
                "max_constants",
                "kMaxConstants",
                8,
                "Constants in one pipeline descriptor.",
            ),
        ),
    )
    same("src/compute/programs/piece.h", rank_max="wire_max_dims")
    f = "src/runtime/scene/path.h"
    same(
        f,
        kMaxPathBytes="scene_path_max",
        kMaxPathSegments="scene_path_segments_max",
        kMaxSegmentBytes="wire_name_max",
    )
    f = "src/runtime/audio/audio_engine.h"
    m.bind(f, "wire_audio_min_rate_hz", 8000, "", "kMinSampleRateHz = [8000u]")
    m.bind(f, "wire_audio_max_rate_hz", 192000, "", "kMaxSampleRateHz = [192000u]")
    m.bind(
        f,
        "audio_device_period_ms",
        10,
        "Requested device period and fallback until the first audio snapshot.",
        "period_s = [0.010];",
        reason=m.FRAME,
    )
    m.change(
        f,
        "period_s = caliper_limits::kAudioDevicePeriodMs;",
        "period_s = caliper_limits::kAudioDevicePeriodMs / 1000.0;",
    )
    m.bind(
        "src/runtime/audio/audio_engine.cpp",
        "audio_device_period_ms",
        10,
        "",
        "dev_cfg.periodSizeInMilliseconds = [10];",
    )
    f = "src/runtime/blueprint_runtime/blueprint_offscreen.h"
    m.bind(f, "piece_ui_frame_ms_max", 16, "", "frame_ms_cap = [16.0];")
    m.bind(f, "piece_ui_frame_ms_default", 4, "", "frame_ms_cap = [4.0];")
    m.bind(
        "src/runtime/live/viewer_main.mm",
        "viewer_stats_period_s",
        2.0,
        "Reporting interval for the optional viewer statistics.",
        "now - self.lastStats >= [2.0]",
        "now - last_stats >= [2.0]",
        reason=m.FRAME,
    )
    m.bind(
        "src/runtime/loading/workspace_loading_surfaces.cpp",
        "elapsed_label_s",
        1.0,
        "First complete second in the elapsed time label.",
        "surface.elapsed >= [1.0]",
        reason="The label reports completed whole seconds. Until one full second it would display zero.",
    )


def host():
    sizes(
        "src/core/catalog/catalog_entry.h",
        "catalog_",
        (
            ("columns", "max_columns", 4096, "Columns in one catalog entry."),
            ("column_name", "max_column_name", 256, "Bytes in one column name."),
            ("column_type", "max_column_type", 1024, "Bytes in one column type."),
            ("rank", "max_rank", 8, "Dimensions in one catalog entry."),
            ("warnings", "max_warnings", 16, "Warnings on one catalog entry."),
            ("warning_bytes", "max_warning", 1024, "Bytes in one catalog warning."),
        ),
    )
    sizes(
        "src/core/catalog/catalog.h",
        "catalog_",
        (
            ("default_rows", "default_rows", 20, "Rows per catalog preview."),
            ("slice_axis", "max_slice_axis", 64, "Elements along a preview axis."),
        ),
    )
    sizes(
        "src/core/catalog/catalog.cpp",
        "catalog_",
        (("warning_count", "kMaxWarnings", 32, "Warnings on the complete catalog."),),
    )
    same(
        "src/core/blueprint/validate_history.cpp",
        kMaxHistory="blueprint_max_history_steps",
    )
    same(
        "src/core/commands/schema.h",
        max_value_depth="agent_schema_max_depth",
        max_schema_depth="agent_schema_max_schema_depth",
        max_pattern_input="agent_schema_pattern_max_bytes",
    )
    sizes(
        "src/agent/acp/acp_client.cpp",
        "acp_",
        (
            ("id_bytes", "kMaxIdBytes", 1024, "Bytes in an ACP identifier."),
            ("options", "kMaxOptions", 64, "Options in one ACP request."),
        ),
        m.JOB,
    )
    m.bind(
        "src/cli/cli_setup.cpp",
        "demo_probe_output_cap_bytes",
        256 << 10,
        "",
        "kMaxProbeOutputBytes = [256u * 1024u];",
    )
    m.bind(
        "src/app/platform/login_shell_env.cpp",
        "shell_output_bytes",
        1 << 20,
        "Bytes in the reply from the login shell.",
        "kMaxOutputBytes = [1024u * 1024u];",
        reason=m.JOB,
        kind="input_safety",
    )
    m.bind(
        "src/app/shell/desktop_settings.cpp",
        "desktop_settings_bytes",
        64 << 10,
        "Bytes in the desktop settings file.",
        "kMaxBytes = [64 << 10];",
        reason=m.FRAME,
        kind="input_safety",
    )
    f = "src/runtime/interface_engine/ui_vm.cpp"
    sizes(
        f,
        "ui_",
        (
            (
                "json_nesting",
                "kMaxJsonNestingDepth",
                32,
                "Depth of a JSON value in the UI VM.",
            ),
            ("command_depth", "kCmdArgsMaxDepth", 8, "Depth of UI command arguments."),
            (
                "command_entries",
                "kCmdArgsMaxContainerEntries",
                256,
                "Entries in one UI command argument container.",
            ),
            (
                "command_name_bytes",
                "kCmdNameMaxBytes",
                64,
                "Bytes in the name of a UI command.",
            ),
            (
                "annotation_bytes",
                "kPickAnnotationMaxBytes",
                256,
                "Bytes in a pick annotation.",
            ),
            ("pick_fields", "kPickFieldsMaxKeys", 32, "Keys in a pick record."),
            ("pick_key_bytes", "kPickFieldKeyMaxBytes", 64, "Bytes in a pick key."),
            ("format_bytes", "kMaxFormatBytes", 32, "Bytes in a format string."),
        ),
    )
    m.bind(
        f,
        "blueprint_max_safe_integer",
        9007199254740991,
        "",
        "kMaxSafeInt = [9007199254740991.0];",
    )
    m.bind(
        f,
        "ui_sync_instructions",
        16000000,
        "Instruction count before a synchronous script stops.",
        "synchronous_limit = [16000000];",
        reason=m.JOB,
        kind="tuning",
    )
    sizes(
        "src/runtime/interface_engine/ui_vm_widgets.cpp",
        "ui_",
        (
            ("layout_depth", "kMaxLayoutDepth", 32, "Levels in a widget layout."),
            ("table_depth", "kMaxTableDepth", 4, "Levels of nested widget tables."),
            ("tab_depth", "kMaxTabBarDepth", 4, "Levels of nested tab bars."),
            ("hint_bytes", "kMaxHintBytes", 256, "Bytes in a widget hint."),
        ),
    )

    m.bind(
        "src/runtime/live/live_views_scene.cpp",
        "wire_control_rate_hz",
        30,
        "",
        "now - h.asked_at >= 1.0 / [30.0]",
    )
    m.registry += r"""
[limit.demo_start_limit_s]
summary = "Wait for the first demo run to publish its link after the download."
source = "no reason, goes with Slow Commands as Jobs"
status = "active"
class = "wait"
value = 1800
copies = [
    { file = "src/app/main.cpp", pattern = 'ro\.start_limit_s = (?P<value>1800)\.0;' },
]
"""


def wire():
    header = "sdk/c/include/caliper/live_net.h"
    for key, name, value, summary in (
        (
            "wire_header_bytes",
            "HEADER_BYTES",
            24,
            "Bytes in a Caliper Net frame header.",
        ),
        (
            "wire_section_align",
            "SECTION_ALIGN",
            8,
            "Byte alignment of a binary frame section.",
        ),
    ):
        macro = "CALIPER_NET_" + name
        m.register(
            key,
            value,
            summary,
            "Caliper Net v3 frame layout in docs/reference/wire-protocol.md and CaliperNetFrameHeader.",
            [(header, macro)],
            "input_safety",
        )
        text = m.sources.get(header, Path(header).read_text())
        line = next(
            line
            for line in text.splitlines(True)
            if line.startswith("#define " + macro + " ")
        )
        m.change(header, line, "")
        for file in ("sdk/python/caliper/_wire_frame.py", "web/src/protocol/frame.ts"):
            same(file, **{name: key})
    same("web/src/protocol/frame.ts", NAME_MAX="wire_name_max")
    cpp = "src/protocol/net/wire_programs.cpp"
    same(cpp, kParamNameMax="wire_name_max")
    m.bind(
        cpp,
        "program_tensor_axes_max",
        4,
        "Maximum rank of a program output tensor.",
        "bool tensor_shape_ok(const Json& v) {\n    if (!v.is_array() || v.size() < 1 || v.size() > [4])",
        reason="Caliper Net v3.2, PROGRAM output shape in the tensor output specification.",
        kind="input_safety",
    )
    for file in (
        "web/src/protocol/messages.ts",
        "sdk/python/caliper/_wire_programs.py",
    ):
        same(
            file,
            PROGRAM_PARAM_NAME_MAX="wire_name_max",
            TENSOR_AXES_MAX="program_tensor_axes_max",
        )


def catalog():
    global_file = "src/core/session/session_catalog.cpp"
    defaults = "src/core/catalog/catalog.h"
    m.bind(
        defaults,
        "catalog_default_list",
        100,
        "Default entries per catalog list page.",
        "limit = [100];",
        "default_list = [100];",
        reason=m.FRAME,
        kind="tuning",
    )
    m.bind(defaults, "catalog_default_rows", 20, "", "limit = [20];")
    m.bind(
        defaults,
        "catalog_stats_elements",
        1 << 26,
        "Elements per tensor statistics sample.",
        "max_stats_elements = [std::uint64_t(1) << 26];",
        reason=m.FRAME,
        kind="tuning",
    )
    m.change(
        global_file,
        'int_arg(a, "limit", 100)',
        'int_arg(a, "limit", CatalogSampleLimits::default_list)',
    )
    m.change(
        global_file,
        'int_arg(a, "limit", 20)',
        'int_arg(a, "limit", CatalogSampleLimits::default_rows)',
    )
    m.bind(
        global_file,
        "query_page_rows",
        1000,
        "Rows in a data query page when the caller omits its limit.",
        'int_arg(a, "limit", [1000])',
        reason=m.JOB,
        kind="tuning",
    )
    same("src/core/loaders/store.h", row_limit="query_page_rows")
    m.bind(
        "src/core/loaders/store.cpp",
        "catalog_max_sample_rows",
        1000,
        "",
        "if (limit > [1000]) limit =",
        ") limit = [1000];",
    )
    m.bind(
        "src/core/session/resolve.h",
        "resolve_max_rows",
        100000,
        "",
        "max_rows = [100000];",
    )
    m.bind(
        "src/core/session/resolve.h",
        "resolve_max_cells",
        1 << 22,
        "",
        "max_cells = [std::uint64_t(1) << 22];",
    )
    m.change(
        "src/core/session/loader_catalog.cpp",
        "request.limit, 10000);",
        "request.limit);",
    )
    for key in (
        "instrument_subfolders_max",
        "query_max_json_bytes",
        "resolve_max_rows",
        "resolve_max_cells",
        "resolve_max_tensor_bytes",
    ):
        start = m.registry.index("source = ", m.registry.index("[limit." + key + "]"))
        end = m.registry.index("\n", start)
        m.registry = m.registry[:start] + f'source = "{m.FRAME}"' + m.registry[end:]


def main():
    for group in sys.argv[1:]:
        {
            "catalog": catalog,
            "wire": wire,
            "sdk": sdk,
            "graphics": graphics,
            "host": host,
        }[group]()
    for file, text in m.sources.items():
        Path(file).write_text(text)
    m.REGISTRY.write_text(m.registry)


if __name__ == "__main__":
    main()
