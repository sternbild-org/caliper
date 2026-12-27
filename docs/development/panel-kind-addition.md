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

`blueprint::kFrozenPanelPrimitives` in `src/core/blueprint/blueprint.h` locks the eight declarative panel primitives. In `src/runtime/blueprint_runtime/blueprint_runtime.cpp`, `draw_blueprint_panel()` calls `draw_panel_component()` for stock content. The component kit in `src/runtime/blueprint_runtime/component_kit.cpp` maps each primitive to its stock Luau piece and selects the newest version. `draw_blueprint_panel()` draws the panel frame and the progress overlay.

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

For a custom panel, add a `[ui]` section to `piece.toml` and export `draw` from `ui.luau`. See `src/compute/programs/piece_checks.cpp` for the file requirements and [UI Pieces](piece-interfaces.md) for the available functions. For a built-in piece, follow [Library Piece Addition](library-piece-addition.md).

In the blueprint, give `[[panel]]` an ID and set `primitive = "ui"`. Set `panel` in `[[program]]` to that ID. Pin the piece by name, version, origin and hash. Use `from = "library"` for a built-in piece. The fixture in `src/core/blueprint/tests/fixtures/piece-interface.blueprint.toml` shows the equivalent inline piece and panel binding.

## Primitive Parity Tests

For a stock piece, run `builder_blueprint` for `src/core/blueprint/tests/test_schema.cpp` and `src/core/blueprint/tests/test_codec.cpp`. Run `caliper_blueprint_runtime` and `caliper_blueprint_runtime_gpu` for the native cases. These include `src/runtime/blueprint_runtime/tests/test_blueprint_prepare.cpp`, `src/runtime/blueprint_runtime/tests/test_blueprint_draw.cpp` and `src/runtime/blueprint_runtime/tests/test_component_kit.cpp`.

Check that `tests/interface/draw_parity/dashboard/blueprint.toml` exercises the affected primitive. Run the CTest entry `caliper_draw_parity_dashboard_app` to supply the native images for `web/test/session_page_parity.spec.ts`. For a custom UI piece, use `caliper_ui_parity_app` and `web/test/session_ui_parity.spec.ts`. Run the applicable browser suite with current WebAssembly views.
