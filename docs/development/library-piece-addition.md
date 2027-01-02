# Library Piece Addition

A library piece has a manifest and code for computation, graphics or a user interface. Standalone library pieces require no C++ edits because the build embeds piece folders automatically. See [Graphics and Pieces](graphics-and-pieces.md) for the piece runtime and [Piece Format Reference](../reference/piece-format.md) for the complete schema.

## Standalone Piece Layout

Place a new version 1 library piece inside `src/compute/programs/library/pieces/<name>/1/`. The folder holds `piece.toml` and the files that the piece needs. These can include `ui.luau`, `common.wgsl`, `derive.wgsl`, and `draw.wgsl`. Shared WGSL modules live under `src/compute/programs/library/lib/`, which provides `camera`, `colormap`, `easing`, and `pick`.

At configure time, `src/compute/programs/programs_text.cmake` runs `caliper_programs_text_source` with `CONFIGURE_DEPENDS` globs over `library/lib/` and `library/pieces/`. That function writes `caliper_programs_text.cpp`, which defines `draw_prelude()`, `lib_modules()`, `lib_module()`, and `library_files()`. Both the headless builder library and Caliper JS (`web/wasm/`) link that generated source, and every host reads one copy.

Follow these steps to add a standalone library piece:

1. Create `src/compute/programs/library/pieces/<name>/1/piece.toml`. Match `name` to the folder and set `version = 1`. See `src/compute/programs/library/pieces/arrows/1/piece.toml` for an example.
2. Declare at least one of `[derive]`, `[draw]` and `[ui]` in `piece.toml`. Supply `derive.wgsl` for `[derive]`, `draw.wgsl` for `[draw]` and `ui.luau` for `[ui]`. Put shared WGSL functions in `common.wgsl` if necessary. See `src/compute/programs/piece_checks.cpp` for the file checks.
3. Build `caliper_programs` from `src/compute/programs/CMakeLists.txt`. The rules in `src/compute/programs/programs_text.cmake` detect new files and changes to files.
4. Run `python3 tools/package/build_wasm.py` to rebuild WebAssembly views in `sdk/python/caliper/_web/`.
5. Run `caliper_piece_commands_tests`, which checks each piece of the built-in library. If the piece needs a new manifest rule, add a case to `src/compute/programs/tests/test_pieces.cpp`. Run the applicable [piece verification suites](#piece-verification-suites).

`PieceLibrary` in `src/core/session/piece_library.cpp` checks the name and version against the folder. The scene helper `library_piece()` in `src/runtime/draw/library_pieces.cpp` accepts only version 1.

## Entity Overrides and Scene Routes

For a standalone piece, set `name`, `version`, `hash` and `from = "library"` in the piece pin of `[[program]]`. If the piece has `[draw]` or `[ui]`, set `panel` to the ID of a `scene` or `ui` panel. The interface of a piece appears only in a `ui` panel. See `src/core/blueprint/validate.cpp` for the checks.

For an entity override, add a batch builder in `src/runtime/blueprint_runtime/blueprint_entities.cpp`. Use `surface_piece()` as an example. In `apply_entity_scene()`, call `set_piece_batch()` to install the override and to clear it.

Scene-wired pieces carry live batches from Caliper Py over the Caliper Net wire protocol (version 3.2) under capability `scene_pieces`. A new scene-wired piece requires coordinated edits across codecs, packers, inbox assembly, and draw writers:

1. Declare the part in `sdk/c/include/caliper/live_net.h`, `sdk/python/caliper/_wire_frame.py` and `sdk/js/protocol/messages.ts`. Add the section order to `src/protocol/net/wire_scene.cpp`, `sdk/python/caliper/_wire_scenes.py` and `sdk/js/protocol/messages.ts`. Add the piece to `scene_piece_fits()` in `src/protocol/net/wire_scene.cpp` and to `SCENE_PIECES` in `sdk/python/caliper/_wire_scenes.py` and `sdk/js/protocol/scenes.ts`.
2. Add the pin, route rule, and host array packer in `sdk/python/caliper/_scene_pieces.py` (`PINS`, `route()`, `pack()`). Add a public method for a new part to `sdk/python/caliper/_scene.py`.
3. Add resource assembly and array unpack helpers in `src/runtime/live/scene_piece_form.cpp` (`ScenePieceInbox`, `scene_piece_arrays()`).
4. Add the resource writer in `src/runtime/draw/scene_pieces.cpp` to fill piece buffers with resolved colormaps and transforms.

## WGSL Sandbox and Manifest Rules

The piece checks are in `src/compute/programs/piece_checks.cpp`, `src/compute/programs/piece_reflection.cpp`, and `src/compute/programs/pieces.cpp`. Full schema keys and refusal codes appear in [Piece Format Reference](../reference/piece-format.md).

Layout fields accept only seven aligned WGSL types: `f32`, `i32`, `u32`, `vec2<f32>`, `vec4<f32>`, `vec2<u32>`, and `vec4<u32>`. Non-draw buffer elements also accept narrow `u8` and `u16` values, which generate checked `<id>_at()` accessors. The validator refuses `vec3` in all layouts because its alignment differs from its byte size.

`check_piece_source()` in `src/compute/programs/pieces.cpp` refuses an initial `enable`, `requires` or `diagnostic` directive. Piece reflection refuses the entry point name `main`. During draw composition, `blank_other_entries()` in `src/compute/programs/compose_draw.cpp` replaces unrelated entry points with spaces and keeps line numbers intact. As a result, a compute entry that writes a `[[draw.buffers]]` binding does not break compilation of a read-only render pass.

The registry gives these WGSL limits. The workgroup storage limit applies to each compute pass.

<!-- BEGIN generated registry limits wgsl -->
| Limit | Value |
|---|---|
| Maximum total compute shader invocations in one WGSL workgroup. | 256 |
| Maximum inter-stage shader variables passed between vertex and fragment entries. | 16 |
| Maximum bytes of `var&lt;workgroup&gt;` variables that one compute pass of a piece uses. | 16384 |
| Maximum storage buffers bound in a single WGSL shader stage. | 8 |
<!-- END generated registry limits wgsl -->

Each draw stage reserves one storage slot for `caliper_selection`. A piece can use the other seven slots. The axis limits of `kWorkgroupAxisMax` apply in addition to the total invocation limit.

<!-- by hand: No declaration combines the sampled texture check, prelude reservations and axis limits. -->
| Limit Category | Source Constant or Check | Enforced Cap |
|---|---|---|
| Sampled textures per draw pass | `check_web_limits()` | 16 total (with `caliper_colormaps` and read targets) |
| Workgroup invocations and axes | `piece_reflection.cpp` | max `(256, 256, 64)` per axis |

The [piece limits](../reference/piece-format.md#quantitative-limits) give the constants for dispatch, private and published resources, strings and labels. The fixed limit for all published resources of one piece is `kPublishedBytesMax`.
The step history has a separate memory budget. Its floor equals that fixed limit. The table lists the settings that the registry checks in `piece.h`. See [Product Limits](../reference/limits.md) for their units and scope.

<!-- BEGIN generated registry settings src/compute/programs/piece.h -->
| Setting | Value |
|---|---|
| `history_resource_budget` | derived_budget (basis=history_budget), floor 512 MiB |
| `piece_ui_frame_ms_default` | 4 |
| `piece_ui_frame_ms_max` | 16 |
| `program_source_max` | 65536 |
| `program_max_inputs` | 8 |
| `program_memory_mb_max` | 512 |
| `program_workgroups_max` | 65535 |
| `program_params_max` | 16 |
| `wire_resource_max_count` | 8 |
| `wire_resource_version_max_bytes` | 134217728 |
| `wire_resource_texture_version_max_bytes` | 268435456 |
| `wire_resource_stride_max` | 256 |
| `wire_resource_side_max` | 8192 |
| `wire_piece_name_max` | 32 |
| `wire_piece_version_max` | 1000000 |
| `piece_max_fields` | 16 |
| `piece_buffer_count_max` | 33554432 |
| `piece_private_resource_bytes` | 67108864 |
| `piece_max_derive_passes` | 8 |
| `piece_max_draw_passes` | 16 |
| `piece_max_draw_buffers` | 4 |
| `piece_max_targets` | 4 |
| `piece_max_imports` | 8 |
| `piece_max_depends` | 8 |
| `piece_max_sample_bytes` | 1048576 |
| `piece_max_instances` | 4194304 |
| `piece_max_vertices` | 65536 |
| `piece_draw_frame_ms_max` | 16 |
| `piece_max_pick_fields` | 8 |
| `piece_max_strings` | 4096 |
| `piece_max_buffer_strings` | 8224 |
| `piece_max_string_bytes` | 64 |
| `piece_max_labels` | 512 |
| `piece_keep_versions_max` | 4096 |
| `piece_ui_source_max` | 262144 |
| `program_default_memory_mb` | 64 |
| `history_resource_keep_default` | 256 |
<!-- END generated registry settings src/compute/programs/piece.h -->

## Piece Verification Suites

Run `caliper_piece_commands_tests` to check the built-in pieces, and `builder_programs` to check the manifest rules. The draw tests in `caliper_gfx_draw_tests` use a recording backend. See `src/runtime/draw/tests/test_draw_runtime.cpp`. On a Mac, run `caliper_gfx_tests` for the Metal cases in `tests/interface/gfx/platform/gfx_pieces_mac.cpp`.

Use a Mac with a Metal device that MPS supports. Set `CALIPER_DRAW_PARITY_DIR` to the fixture folder. Pass that folder to both `caliper_draw_parity_app` and `caliper_scene_parity_app`. Build the module with `python3 tools/package/build_wasm.py --tests`. Then run `web/test/draw_parity.spec.ts` to compare the WebGPU images with the native images.

For interpretability pieces, run the contract, hover, and GPU tests in `tests/interface/interp_pieces/` with `web/test/interp_pieces.spec.ts`.

Each input or parameter title forms part of the piece hash. The manifest of `image@1` declares the shared titles for `depth@1` and `segmentation@1`. The manifest of `lines@1` declares the width title for `arrows@1`, `frustum@1` and `path@1`. Run `python3 -m unittest tests/commands/tools/test_wgsl_examples.py` to check these titles against their declarations.
