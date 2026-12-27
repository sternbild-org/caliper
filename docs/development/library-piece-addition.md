# Library Piece Addition

A library piece has a manifest and code for computation, graphics or a user interface. Standalone library pieces require no C++ edits because the build embeds piece folders automatically. See [Graphics and Pieces](graphics-and-pieces.md) for the piece runtime and [Piece Format Reference](../reference/piece-format.md) for the complete schema.

## Standalone Piece Layout

Place a new version 1 library piece inside `src/compute/programs/library/pieces/<name>/1/`. The folder holds `piece.toml` and up to three shader files: `common.wgsl`, `derive.wgsl`, and `draw.wgsl`. Shared WGSL modules live under `src/compute/programs/library/lib/`, which provides `camera`, `colormap`, `easing`, and `pick`.

At configure time, `src/compute/programs/programs_text.cmake` runs `caliper_programs_text_source` with `CONFIGURE_DEPENDS` globs over `library/lib/` and `library/pieces/`. That function writes `caliper_programs_text.cpp`, which defines `draw_prelude()`, `lib_modules()`, `lib_module()`, and `library_files()`. Both the headless builder library and Caliper JS (`web/wasm/`) link that generated source, and every host reads one copy.

Follow these steps to add a standalone library piece:

1. Create `src/compute/programs/library/pieces/<name>/1/piece.toml`. Match `name` to the folder and set `version = 1`.
2. Declare each applicable section in `piece.toml`. Supply `derive.wgsl` for `[derive]`, `draw.wgsl` for `[draw]` and `ui.luau` for `[ui]`. Put shared WGSL functions in `common.wgsl` if necessary. See `src/compute/programs/piece_checks.cpp` for the file checks.
3. Build `caliper_programs` from `src/compute/programs/CMakeLists.txt`. The rules in `src/compute/programs/programs_text.cmake` detect new files and changes to existing files.
4. Run `python3 tools/package/build_wasm.py` to rebuild WebAssembly views in `sdk/python/caliper/_web/`. The target in `web/wasm/CMakeLists.txt` uses the same piece files.
5. Add a case for the piece to `src/compute/programs/tests/test_pieces.cpp`. Run the applicable [piece verification suites](#piece-verification-suites).

`PieceLibrary` in `src/core/session/piece_library.cpp` accepts each version whose name and version match its folder. The scene helper `library_piece()` in `src/runtime/draw/library_pieces.cpp` accepts only version 1.

## Entity Overrides and Scene Routes

In the blueprint, add a `[[program]]` entry with the piece name, version, hash and `from = "library"`. For a draw program, set `panel` to the ID of a `scene` or `ui` panel. See the checks in `src/core/blueprint/validate.cpp`.

For an entity override, add a batch builder in `src/runtime/blueprint_runtime/blueprint_entities.cpp`. Follow `surface_piece()` for the array layout and pick fields. In `apply_entity_scene()`, call `set_piece_batch()` to install the batch and clear it when the entity goes away.

Scene-wired pieces carry live batches from Caliper Py over the Caliper Net wire protocol (version 3.2) under capability `scene_pieces`. A new scene-wired piece requires coordinated edits across codecs, packers, inbox assembly, and draw writers:

1. Declare the part in `sdk/c/include/caliper/live_net.h` and `sdk/js/protocol/messages.ts`. Update section order and checks in `src/protocol/net/wire_scene.cpp`, `sdk/python/caliper/_wire_scenes.py` and `sdk/js/protocol/scenes.ts`.
2. Add the pin, route rule and array packer in `sdk/python/caliper/_scene_pieces.py` (`PINS`, `route()`, `pack()`). For a new public part, add its producer method to `sdk/python/caliper/_scene.py`.
3. Update `ScenePieceInbox` and `scene_piece_arrays()` in `src/runtime/live/scene_piece_form.cpp`. Check the native and browser consumers in `src/runtime/live/live_net_source.mm` and `web/wasm/src/net_source.cpp`. Follow `SceneView::apply()` in `src/runtime/live/live_scene.cpp` to the decoder in `src/runtime/live/scene_legacy.cpp`. Keep the part order consistent with the primitives in `src/runtime/scene/scene.h`.
4. Add the converter to `ScenePieces::take()` in `src/runtime/draw/scene_pieces.cpp`. Use `sync()` for resolved styles and colormaps and `frame_of()` for resources and transforms.

## WGSL Sandbox and Manifest Rules

The piece checks use `src/compute/programs/piece_checks.cpp`, `src/compute/programs/piece_reflection.cpp` and `src/compute/programs/pieces.cpp`. Full schema keys and refusal codes appear in [Piece Format Reference](../reference/piece-format.md).

Layout fields accept only seven aligned WGSL types: `f32`, `i32`, `u32`, `vec2<f32>`, `vec4<f32>`, `vec2<u32>`, and `vec4<u32>`. Non-draw buffer elements also accept narrow `u8` and `u16` values, which generate checked `<id>_at()` accessors. The validator refuses `vec3` in all layouts because its alignment differs from its byte size.

`check_piece_source()` in `src/compute/programs/pieces.cpp` refuses an initial `enable`, `requires` or `diagnostic` directive. Piece reflection refuses the entry point name `main`. During draw composition, `blank_other_entries()` in `src/compute/programs/compose_draw.cpp` replaces unrelated entry points with spaces and keeps line numbers intact. As a result, a compute entry that writes a `[[draw.buffers]]` binding does not break compilation of a read-only render pass.

| Limit Category | Source Constant or Check | Enforced Cap |
|---|---|---|
| Storage buffers per draw stage | `check_web_limits()` | 8 total (7 piece buffers plus `caliper_selection`) |
| Sampled textures per draw pass | `check_web_limits()` | 16 total (with `caliper_colormaps` and read targets) |
| Workgroup invocations and axes | `piece_reflection.cpp` | 256 invocations, max `(256, 256, 64)` per axis |
| Workgroup memory per compute pass | `piece_reflection.cpp` | 16,384 bytes of `var<workgroup>` |
| Dispatch workgroups per axis | `kWorkgroupsMax` | 65,535 per dimension |
| Private resource or draw buffer | `kResourceBytesMax` | 64 MiB |
| Published buffer resource | `kPublishedResourceBytesMax` | 128 MiB |
| Published texture resource | `kPublishedTextureBytesMax` | 256 MiB (max side 8,192 pixels) |
| All published resources combined | `kPublishedBytesMax` | 512 MiB |
| Literal text table strings | `kStrings` | 4,096 strings |
| Buffer text table strings | `kBufferStrings` | 8,224 strings |
| Bytes per text string | `kStringBytes` | 64 UTF-8 bytes |
| Placed labels per frame | `kLabels` | 512 labels |

## Piece Verification Suites

Run `builder_programs` for manifest checks and `caliper_gfx_draw_tests` for draw checks. The cases in `src/runtime/draw/tests/test_draw_runtime.cpp` use a recording backend. On a Mac, run `caliper_gfx_tests` for the [Metal cases](testing.md#programmable-graphics-tests). The root `CMakeLists.txt` adds these cases to the target. For a derive section, run `caliper_producer_tests` and, on a Mac, `caliper_producer_gpu_tests` from `src/compute/producer/CMakeLists.txt`.

For draw parity, extend `tests/support/draw_parity/parity_fixture.h` or `tests/interface/draw_parity/scene_parity.h` to exercise the piece. Use a Mac with a Metal device that MPS supports. Set `CALIPER_DRAW_PARITY_DIR` to the fixture folder. Pass that folder to both `caliper_draw_parity_app` and `caliper_scene_parity_app`. Set `CALIPER_WASM_DIR` to the folder with the WebAssembly views. Then run `web/test/draw_parity.spec.ts` to compare the WebGPU images with the native images.

For interpretability pieces, add the applicable cases to `tests/interface/interp_pieces/test_contracts.cpp`, `tests/interface/interp_pieces/test_hover.cpp` and `tests/interface/interp_pieces/test_gpu.mm`. Run `caliper_interp_piece_contracts` and `caliper_interp_hover_tests`. Run `caliper_interp_piece_gpu` to produce the fixtures for `web/test/interp_pieces.spec.ts`. Then run that browser suite.
