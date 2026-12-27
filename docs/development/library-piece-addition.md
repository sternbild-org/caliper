# Library Piece Addition

A library piece defines a reusable unit of programmable graphics with one manifest and up to three WGSL files. Standalone library pieces require no C++ edits because the build embeds piece folders automatically. See [Graphics and Pieces](graphics-and-pieces.md) for the piece runtime and [Piece Format Reference](../reference/piece-format.md) for the complete schema.

## Standalone Piece Layout

Place a new version 1 library piece inside `src/compute/programs/library/pieces/<name>/1/`. The folder holds `piece.toml` and up to three shader files: `common.wgsl`, `derive.wgsl`, and `draw.wgsl`. Shared WGSL modules live under `src/compute/programs/library/lib/`, which provides `camera`, `colormap`, `easing`, and `pick`.

At configure time, `src/compute/programs/programs_text.cmake` runs `caliper_programs_text_source` with `CONFIGURE_DEPENDS` globs over `library/lib/` and `library/pieces/`. That function writes `caliper_programs_text.cpp`, which defines `draw_prelude()`, `lib_modules()`, `lib_module()`, and `library_files()`. Both the headless builder library and Caliper JS (`web/wasm/`) link that generated source, and every host reads one copy.

Follow these steps to add a standalone library piece:

1. Create `src/compute/programs/library/pieces/<name>/1/piece.toml` with `version = 1` and valid manifest keys.
2. Add `derive.wgsl`, `draw.wgsl`, or both, plus optional helper functions in `common.wgsl`.
3. Reconfigure and build the native target to embed the new folder through `programs_text.cmake`.
4. Run `python3 tools/package/build_wasm.py` to rebuild WebAssembly views in `sdk/python/caliper/_web/`.
5. Run the manifest, native GPU runtime, and browser parity test suites.

`library_piece()` in `src/runtime/draw/library_pieces.cpp` loads only version 1 manifests whose path equals `pieces/<name>/1`. It skips any other version number or folder mismatch at lookup time.

## Entity Overrides and Scene Routes

Standalone pieces run through `[[program]]` bindings in a blueprint, while built-in scene entities use two deeper paths. Blueprint-entity overrides convert declarative `[[panel.entity]]` arrays inside a `scene` panel into scene batches and pick fields. To add a blueprint-entity override, add one array builder in `src/runtime/blueprint_runtime/blueprint_entities.cpp`.

Scene-wired pieces carry live batches from Caliper Py over the Caliper Net wire protocol (version 3.2) under capability `scene_pieces`. A new scene-wired piece requires coordinated edits across codecs, packers, inbox assembly, and draw writers:

1. Register part constants, section order, and checks in `sdk/c/include/caliper/live_net.h`, `src/protocol/net/wire_scene.cpp`, `sdk/python/caliper/_wire_scenes.py`, and `sdk/js/protocol/scenes.ts`.
2. Add the pin, route rule, and host array packer in `sdk/python/caliper/_scene_pieces.py` (`PINS`, `route()`, `pack()`).
3. Add resource assembly and array unpack helpers in `src/runtime/live/scene_piece_form.cpp` (`ScenePieceInbox`, `scene_piece_arrays()`).
4. Add the resource writer in `src/runtime/draw/scene_pieces.cpp` to fill piece buffers with resolved colormaps and transforms.

## WGSL Sandbox and Manifest Rules

Every piece manifest and shader module passes strict validation in `src/compute/programs/piece_checks.cpp`, `src/compute/programs/piece_reflection.cpp`, and `src/compute/programs/sandbox.cpp`. Full schema keys and refusal codes appear in [Piece Format Reference](../reference/piece-format.md).

Layout fields accept only seven aligned WGSL types: `f32`, `i32`, `u32`, `vec2<f32>`, `vec4<f32>`, `vec2<u32>`, and `vec4<u32>`. Non-draw buffer elements also accept narrow `u8` and `u16` values, which generate checked `<id>_at()` accessors. The validator refuses `vec3` in all layouts because its alignment differs from its byte size.

`check_source()` in `src/compute/programs/sandbox.cpp` refuses `enable`, `requires`, and `diagnostic`, and no entry point may take the name `main`. During draw composition, `blank_other_entries()` in `src/compute/programs/compose_draw.cpp` replaces unrelated entry points with spaces and keeps line numbers intact. As a result, a compute entry that writes a `[[draw.buffers]]` binding does not break compilation of a read-only render pass.

The registry gives these WGSL limits. The workgroup storage limit applies to each compute pass.

<!-- BEGIN generated registry limits wgsl -->
| Limit | Value |
|---|---|
| Maximum total compute shader invocations in one WGSL workgroup. | 256 |
| Maximum inter-stage shader variables passed between vertex and fragment entries. | 16 |
| Maximum bytes of `var&lt;workgroup&gt;` variables that one compute pass of a piece uses. | 16384 |
| Maximum storage buffers bound in a single WGSL shader stage. | 8 |
<!-- END generated registry limits wgsl -->

The stage reserves one storage slot for `caliper_selection`. The axis limits of `kWorkgroupAxisMax` apply in addition to the total invocation limit.

<!-- by hand: No declaration combines the sampled texture check, prelude reservations and axis limits. -->
| Limit Category | Source Constant or Check | Enforced Cap |
|---|---|---|
| Sampled textures per draw pass | `check_web_limits()` | 16 total (with `caliper_colormaps` and read targets) |
| Workgroup invocations and axes | `piece_reflection.cpp` | max `(256, 256, 64)` per axis |

The [piece limits](../reference/piece-format.md#quantitative-limits) give the constants for dispatch, private and published resources, strings and labels. The registered limits below also apply to the piece manifest and its resources.

<!-- BEGIN generated registry copies src/compute/programs/piece.h -->
| Limit | Value |
|---|---|
| Memory share that published piece resources hold together inside step history. | derived_budget (basis=history_budget), floor 512 MiB |
| Default per-panel quality frame budget in milliseconds when a UI piece omits frame_ms. | 4 |
| Quality frame budget ceiling in milliseconds for a UI piece panel in blueprint.check. | 16 |
| Maximum byte size of one WGSL shader file or program source section. | 65536 |
| Maximum tensor or buffer inputs bound to one GPU program or piece. | 8 |
| Maximum configurable memory limit in megabytes for one GPU program or draw half. | 512 |
| Maximum compute workgroups dispatched along each axis by a GPU program. | 65535 |
| Maximum named uniform parameters on one GPU program or piece. | 16 |
| Maximum resources declared by one GPU piece or program. | 8 |
| Maximum byte size of one published buffer resource version across parts. | 134217728 |
| Maximum byte size of one published texture resource version across parts. | 268435456 |
| Maximum element byte stride of one published piece buffer resource. | 256 |
| Maximum texel width or height of one published texture resource. | 8192 |
| Maximum byte length of a piece manifest name. | 32 |
| Maximum integer version number of a piece pin. | 1000000 |
| Maximum fields declared inside one piece resource struct layout. | 16 |
| Maximum elements declared in one piece buffer resource. | 33554432 |
| Maximum byte size of one private derive resource or draw-half buffer. | 67108864 |
| Maximum compute passes declared in one piece derive half. | 8 |
| Maximum compute and render passes declared in one piece draw half. | 16 |
| Maximum persistent buffers kept between frames by one piece draw half. | 4 |
| Maximum offscreen color targets declared by one piece draw half. | 4 |
| Maximum library WGSL modules imported by one piece. | 8 |
| Maximum piece dependencies declared in one piece manifest. | 8 |
| Maximum total bytes across sample preview files in one piece folder. | 1048576 |
| Maximum render instances submitted by one draw pass of a piece. | 4194304 |
| Maximum vertices per instance submitted by one draw pass of a piece. | 65536 |
| Maximum configurable draw-half frame time limit in milliseconds for a piece. | 16 |
| Maximum resource fields returned in one piece pick event. | 8 |
| Maximum literal strings declared in a piece text table. | 4096 |
| Maximum string entries read from a piece strings_from buffer. | 8224 |
| Maximum UTF-8 bytes in one piece text table string entry. | 64 |
| Maximum labels placed and drawn per frame in a scene or piece panel. | 512 |
| Maximum step-history versions retained for one published piece resource. | 4096 |
| Maximum UTF-8 byte length of one ui.luau UI piece script source file. | 262144 |
| Default GPU memory limit in megabytes for one derive program or draw half. | 64 |
| Default number of published versions retained per GPU piece resource in step history. | 256 |
<!-- END generated registry copies src/compute/programs/piece.h -->

## Piece Verification Suites

Verify every new piece across manifest checks, native GPU execution, interpretability contracts, and browser WebGPU parity. Run `src/runtime/draw/tests/test_draw_runtime.cpp` for compile, reflection, budget, and pick checks on native hosts.

Use a Mac with a Metal device that MPS supports. Set `CALIPER_DRAW_PARITY_DIR` to the fixture folder. Pass that folder to both `caliper_draw_parity_app` and `caliper_scene_parity_app`. Set `CALIPER_WASM_DIR` to the folder with the WebAssembly views. Then run `web/test/draw_parity.spec.ts` to compare the WebGPU images with the native images.

For interpretability pieces, run the contract, hover, and GPU tests in `tests/interface/interp_pieces/` with `web/test/interp_pieces.spec.ts`.
