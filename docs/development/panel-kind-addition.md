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

The list `blueprint::kFrozenPanelPrimitives` in `src/core/blueprint/blueprint.h` fixes the eight declarative primitives. The component kit in `src/runtime/blueprint_runtime/component_kit.cpp` selects the newest stock piece for each primitive. In `src/runtime/blueprint_runtime/blueprint_runtime.cpp`, `draw_blueprint_panel()` uses that piece for the content. It uses ImGui for the frame and the progress indicator.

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

For a custom panel, declare `[ui]` in `piece.toml` and supply `draw(ctx)` in `ui.luau`. The file checks are in `src/compute/programs/piece_checks.cpp`. See [UI Pieces](piece-interfaces.md) for the available functions and [Library Piece Addition](library-piece-addition.md) for built-in pieces.

Set `primitive = "ui"` in `[[panel]]`. Set `panel` in `[[program]]` to the same panel ID. Specify `name`, `version`, `from` and `hash` in the piece pin. The example in `src/core/blueprint/tests/fixtures/piece-interface.blueprint.toml` uses `from = "inline"`. Use `from = "library"` for a built-in piece.

## Primitive Parity Tests

Check the cases in `src/core/blueprint/tests/test_schema.cpp` and `src/core/blueprint/tests/test_codec.cpp`. Run the native cases in `src/runtime/blueprint_runtime/tests/test_blueprint_draw.cpp` and `src/runtime/blueprint_runtime/tests/test_component_kit.cpp`.

The fixture in `tests/interface/draw_parity/dashboard/blueprint.toml` covers only `scene` and `series`. Check that the fixture exercises the changed primitive before you compare images in `web/test/session_page_parity.spec.ts`. For a piece with a `[ui]` section, add a case to `tests/interface/ui_parity/ui_parity_app.cpp` and run `web/test/session_ui_parity.spec.ts`. That test draws only the pieces of this file.
