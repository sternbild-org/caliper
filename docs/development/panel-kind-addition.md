# Panel Primitive Addition

The declarative `blueprint::Primitive` list is frozen, and Caliper adds no new declarative panel primitive. Saved blueprints keep their eight declarative primitives (`series`, `heatmap`, `points`, `histogram`, `table`, `image`, `text`, and `scene`) plus `ui`. New custom visuals belong in sandboxed Luau UI pieces (`primitive = "ui"`, [UI Pieces](piece-interfaces.md)) or standalone GPU library pieces ([Library Piece Addition](library-piece-addition.md)).

## Visual Taxonomies

Caliper separates five visual taxonomies across its headers and runtimes. Mixed taxonomies create schema drift or break browser parity.

| Taxonomy | Definition Location | Current Scope |
|---|---|---|
| `blueprint::Primitive` | `src/core/blueprint/blueprint.h` | Frozen at eight declarative panel kinds (`series`, `heatmap`, `points`, `histogram`, `table`, `image`, `text`, `scene`) plus `ui` |
| `blueprint::DrawKind` | `src/core/blueprint/entity.h` | Three declarative geometry kinds inside a `scene` panel: `points`, `lines`, `surface` |
| `blueprint::ControlKind` | `src/core/blueprint/control.h` | Frozen at three layout control widgets: `slider`, `button`, and `transport` |
| `CaliperLiveKind` | `sdk/c/include/caliper/live.h` | Six live payloads including `HEATMAP`, `IMAGE`, `POINTS`, `SERIES`, `HISTOGRAM` and `AUDIO` |
| `PanelRenderer` | `src/runtime/blueprint_runtime/blueprint_offscreen.h` | Abstract offscreen callback interface that renders one panel to PNG for `panel.render` |

## Frozen Primitive Lowering

`blueprint::kFrozenPanelPrimitives` in `src/core/blueprint/blueprint.h` locks the eight declarative panel primitives. In `src/runtime/blueprint_runtime/blueprint_runtime.cpp`, `draw_blueprint_panel()` lowers each frozen primitive to its built-in stock Luau piece under `src/compute/programs/library/pieces/panel_<primitive>/<version>/`. It uses the newest version of the piece. No hard-coded ImGui or ImPlot3D panel draw paths remain in `blueprint_runtime.cpp`.

The browser compiles the same blueprint runtime and stock pieces to WebAssembly.

| Frozen Primitive | Stock Piece |
|---|---|
| `series` | `panel_series@1` |
| `heatmap` | `panel_heatmap@1` |
| `points` | `panel_points@1` |
| `histogram` | `panel_histogram@1` |
| `table` | `panel_table@1` |
| `image` | `panel_image@1` |
| `text` | `panel_text@2` |
| `scene` | `panel_scene@2` |

## Custom Visuals in UI Pieces

To add a new visual panel, author a versioned piece with `piece.toml` and `ui.luau` (plus optional `derive.wgsl` and `draw.wgsl` halves) instead of extending `blueprint::Primitive`. Bind the piece from a `[[panel]]` with `primitive = "ui"` and a `[[program]]` pin. Follow [UI Pieces](piece-interfaces.md) for the immediate-mode `ui`, `plot`, `canvas`, `scene`, and host furniture APIs, and follow [Library Piece Addition](library-piece-addition.md) when a piece ships in the built-in library.

## Primitive Parity Tests

Changes to the eight frozen stock pieces or their preparation code require coverage across native and browser parity suites. Run schema and codec tests in `src/core/blueprint/tests/`, native draw and stock-piece checks in `src/runtime/blueprint_runtime/tests/test_blueprint_draw.cpp` and `src/runtime/blueprint_runtime/tests/test_component_kit.cpp`, and browser parity in `web/test/session_page_parity.spec.ts`.
