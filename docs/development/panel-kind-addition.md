# Panel Primitive Addition

The declarative `blueprint::Primitive` list is frozen, and Caliper adds no new declarative panel primitive. Saved blueprints keep their eight declarative primitives (`series`, `heatmap`, `points`, `histogram`, `table`, `image`, `text`, and `scene`) plus `ui`. New custom visuals belong in sandboxed Luau UI pieces (`primitive = "ui"`, [UI Pieces](piece-interfaces.md)) or standalone GPU library pieces ([Library Piece Addition](library-piece-addition.md)).

## Visual Taxonomies

The blueprint schema gives the values for panels, scene entities and controls. The patch commands `panel.patch` and `control.patch` use the same values for their respective fields.

<!-- BEGIN checked schemas taxonomies -->
| Taxonomy | Definition Location | Field | Values |
|---|---|---|---|
| `blueprint::Primitive` | `src/core/blueprint/blueprint.h` | `primitive` | `series, heatmap, points, histogram, table, image, text, scene, ui` |
| `blueprint::DrawKind` | `src/core/blueprint/entity.h` | `draw` | `points, lines, surface` |
| `blueprint::ControlKind` | `src/core/blueprint/control.h` | `kind` | `slider, button, transport` |
<!-- END checked schemas taxonomies -->

Keep the live payloads and the renderer separate from these fields. `CaliperLiveKind` in `sdk/c/include/caliper/live.h` defines `HEATMAP`, `IMAGE`, `POINTS`, `SERIES`, `HISTOGRAM` and `AUDIO`. The callback interface `PanelRenderer` in `src/runtime/blueprint_runtime/offscreen_panel_renderer.h` renders a panel to PNG for `panel.render`.

## Frozen Primitive Lowering

`blueprint::kFrozenPanelPrimitives` in `src/core/blueprint/blueprint.h` locks the eight declarative panel primitives. In `src/runtime/blueprint_runtime/blueprint_runtime.cpp`, `draw_blueprint_panel()` lowers each frozen primitive to its built-in stock Luau piece under `src/compute/programs/library/pieces/panel_<primitive>/<version>/`. It uses the newest version of the piece. No hard-coded ImGui or ImPlot3D panel draw paths remain in `blueprint_runtime.cpp`.

The browser compiles the same blueprint runtime and stock pieces to WebAssembly.

<!-- BEGIN generated schemas frozen -->
| Frozen Panel Kind | Piece |
|---|---|
| `series` | `panel_series@1` |
| `heatmap` | `panel_heatmap@1` |
| `points` | `panel_points@1` |
| `histogram` | `panel_histogram@1` |
| `table` | `panel_table@1` |
| `image` | `panel_image@1` |
| `text` | `panel_text@2` |
| `scene` | `panel_scene@2` |
<!-- END generated schemas frozen -->

## Custom Visuals in UI Pieces

To add a new visual panel, author a versioned piece with `piece.toml` and `ui.luau` (plus optional `derive.wgsl` and `draw.wgsl` halves) instead of extending `blueprint::Primitive`. Bind the piece from a `[[panel]]` with `primitive = "ui"` and a `[[program]]` pin. Follow [UI Pieces](piece-interfaces.md) for the immediate-mode `ui`, `plot`, `canvas`, `scene`, and host furniture APIs, and follow [Library Piece Addition](library-piece-addition.md) when a piece ships in the built-in library.

## Primitive Parity Tests

Changes to the eight frozen stock pieces or their preparation code require coverage across native and browser parity suites. Run schema and codec tests in `src/core/blueprint/tests/`, native draw and stock-piece checks in `src/runtime/blueprint_runtime/tests/test_blueprint_draw.cpp` and `src/runtime/blueprint_runtime/tests/test_component_kit.cpp`, and browser parity in `web/test/session_page_parity.spec.ts`.
