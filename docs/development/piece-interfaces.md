# UI Pieces

UI pieces are sandboxed Luau scripts that draw custom interactive panels in Caliper App and Caliper Web. Each UI piece adds a fourth file, `ui.luau`, to the piece folder format. Its immediate-mode interface uses Dear ImGui, ImPlot, a clipped 2-D draw list, and GPU scene viewports. The same C++17 runtime executes scripts on Metal and Vulkan and in `caliper-views.wasm` on WebGPU. UI pieces share the manifest, content hash, and review gate of GPU pieces. See [UI Principles](ui-principles.md) and [Graphics and Pieces](graphics-and-pieces.md).

```mermaid
flowchart LR
    src["piece.toml and ui.luau"] --> check["Luau Strict Type Checker"]
    check --> comp["Luau Bytecode Compiler"]
    comp --> vm["Sandboxed Luau VM"]
    vm --> bind["ImGui, ImPlot, and Draw List"]
    bind --> app["Caliper App (Metal or Vulkan)"]
    bind --> web["Caliper Web (caliper-views.wasm)"]
    vm --> out["Outbound Command Buffer"]
    out --> queue["CommandQueue"]
```

## Piece Format

A UI piece places one optional script file, `ui.luau`, inside the piece folder beside `piece.toml`. Optional WGSL files (`common.wgsl`, `derive.wgsl`, and `draw.wgsl`) live in that same folder when the piece also runs GPU passes. In `piece.toml`, an optional `[ui]` table sets the frame quality budget and interface metadata. Inline `[[piece]]` definitions inside a blueprint store the script under `files.ui` beside `files.common`, `files.derive`, and `files.draw`.

### Format Decision

Two designs can add scripted panels to blueprints. One design defines a separate UI piece kind with its own folder layout, manifest schema, command group, and review path. The chosen design places `ui.luau` as a fourth file inside the piece format ([Piece Format Reference](../reference/piece-format.md)).

Three architectural reasons favor `ui.luau` as a fourth piece file over a separate UI piece kind:

1. **Unified content hash, versions, and provenance review:** The fourth file enters `piece_hash` (`sha256:` over the canonical manifest, imports, and piece files) directly. UI pieces reuse `PieceRef` (`name`, `version`, `from`, `hash`), `provenance.reviewed` gates on foreign blueprints, and immutable folders under `<workspace>/pieces/<name>/<version>/`. All commands of [Piece Library Commands](../reference/mcp-commands.md#piece-library-commands) handle UI pieces without duplicate commands or separate review paths.
2. **Composable GPU and UI pieces:** One versioned piece can carry `[ui]` alone for a pure control or chart panel. A piece can combine `[derive]` and `[ui]` so a GPU compute shader reduces live tensors into published `[[resources]]` for `ui.luau`. It can also combine `[derive]`, `[draw]`, and `[ui]` to pair a GPU scene viewport with a companion inspector panel. One content hash locks the resource struct layouts and the Luau reader together.
3. **Minimal blueprint and validator surface:** Blueprints add `primitive = "ui"` to `[[panel]]`, and a `[[program]]` entry targets it through `panel = "<panel_id>"`. That structure matches how `scene` panels attach `draw.wgsl` pieces. WGSL passes (`check_piece_source` and `resolve_imports` in `src/compute/programs/pieces.cpp`) skip `.luau` files, thus Luau `::` type assertions stay intact. The validator routes `ui.luau` directly to the Luau static checker and bytecode compiler.

### Manifest and Blueprint Integration

A pure UI piece declares its name, version, optional parameters, and `[ui]` table in `piece.toml`. A hybrid piece adds `[[inputs]]`, `[[resources]]`, `[derive]`, or `[draw]` in the same manifest. Each blueprint `[[panel]]` of primitive `ui` owns its layout rectangle. A `ui` panel accepts at most one `[ui]` program plus up to 16 `[draw]` programs, or one hybrid piece with both halves.

```toml
--8<-- "examples/luau/loss_inspector/1/piece.toml"
```

<!-- fragment: Supply the blueprint, metrics source, ema_alpha state, and the actual hash of the workspace piece. -->
```toml
# Blueprint panel and program binding
[[panel]]
id = "loss_ui"
title = "Loss Inspector"
primitive = "ui"
bind = { loss = "metrics.loss" }

[[program]]
id = "loss_inspector_1"
panel = "loss_ui"
piece = { name = "loss_inspector", version = 1, from = "workspace", hash = "sha256:..." }
params = { smoothing = { state = "ema_alpha", default = 0.25 } }
```

### Capture History

The diffusion capture calls the internal `caliper._programs.at_step(step, capture=True)` after it publishes each evaluation.
This option bypasses the program cadence to retain a resource version at each new step.
A repeated step does not duplicate its version, and program memory and time limits still apply.
Training uses the default adaptive cadence.

## Immediate-Mode Interface v1

Every `ui.luau` script executes inside a per-frame immediate-mode contract that mirrors Dear ImGui and ImPlot. The interface applies Sternbild visual tokens and panel clipping automatically. Scripts keep local module state across frames inside their sandboxed VM, and they read blueprint state, sources, and picks through read-only tables. All state changes across the panel boundary pass through typed session APIs or the command queue.

### Script Entry Contract

A `ui.luau` module returns a table with a typed `draw` function:

```luau
--8<-- "examples/luau/loss_inspector/1/ui.luau"
```

Before a piece draws, the runtime opens a clipped, scrollable Dear ImGui child region that fits the panel body. A unique `PushID` scope gives each panel and program its own widget IDs. After `draw(ctx)` returns, the runtime pops the ID scope and closes the child region.

### Complete Frames

Each live UI piece draws in a private context. Widget calls return results to the script in the same draw. The display replays complete frames, with the textures and visible overlays that belong to each frame. While the next frame is incomplete, the panel keeps the last complete frame. When data of a newer step arrives during a draw, the panel shows the complete result of that draw first, and then it draws the newer step. This order is the same during a scrub and during a live run, thus a slow panel can show an earlier step than the scene beside it. A change of the run discards the result. The runtime publishes linked state, hover, selection, and cursor updates when it accepts the complete result. A companion panel can read those updates on its next eligible draw.

The first scene of an app run waits for all built-in shape programs, even those the scene does not use. This set includes the path and surface pieces for blueprint entities. The scene also waits for the key mask and the selection colormap. Each later change of the tree updates the shapes, labels, picks and highlights in the same frame. The blueprint programs can still wait for a new revision.

A scene in a live piece can wait for a program while the piece still accepts input. The viewport shows **Compiling shaders** until the first revision has a result for each program. During a later compile, the last complete set of blueprint programs follows the camera, step and viewport size. A pick uses the programs that drew the scene.

Before the first picture, an interactive scene shows **Rendering first frame** until each bound resource supplies a version or the runtime refuses it. The view then shows all ready shapes and programs together. A program without a valid version draws nothing. It can draw as soon as a valid version arrives. A resize does not restart this wait. A headless shot does not wait for the first resource versions.

Each program keeps its parameter order and input bindings until the new revision is ready. State references and steps still use those bindings. If a source piece does not resolve, the program still reads the step at the cursor from history. When history drops a removed source, the program keeps its last version.

The `draw.state` field of `program.status` shows `waiting` while the requested program compiles. Until the first draw report, the command uses the limits of the requested piece. The viewport changes the blueprint programs together when each has a result. A refusal counts as a result. The other programs draw, and the program status includes the source line when the compiler identifies it.

Each refused revision sends one `refused` event, even when the previous revision also failed.

### Panel Controls

When a script runs across display frames, the panel shows **Held**, the elapsed time for the current load or draw, and **Stop**. Elapsed time includes the time between browser slices. Select **Stop** to cancel the current load or draw. The panel discards unfinished results, keeps the last complete body, and shows **Stopped** with **Restart**. Select **Restart** to run the same source in a fresh Luau VM. The new VM starts with fresh script state.

### Native Stop and Restart

In Caliper App, a separate thread runs each live UI piece. Luau checks for a Stop request at safe points. The app frame thread owns the window and renderer. It replays complete output and applies accepted writes and commands once.

The controls appear in the panel title strip or on the panel body if the strip is hidden. **Stop** is available before the first complete frame and while a popup is open. Offscreen tools such as `panel.render` and `blueprint.check` use bounded synchronous execution.

### Browser Stop and Restart

Caliper Web runs the Luau module and draw in slices on the page's main thread. When a browser frame is due, Luau pauses at an eligible safe point and resumes in a later browser frame. The private context keeps the piece frame open between slices. The page can process input between slices. It draws the controls above the panel content, even before the first complete frame.

Luau cannot pause a callback that a non-yieldable C function invokes, such as a `table.sort` comparator. If the callback returns, Luau can pause at the next eligible safe point. If it loops forever, the page cannot process **Stop**. Only the browser's unresponsive-page prompt can stop the page in this case.

### Layout and Widgets

The `ui` module provides Dear ImGui layout helpers and controls styled through `sternbild::apply_style()` (`src/runtime/ui/sternbild_theme.h`). Callback helpers (`ui.row(fn)`, `ui.column(fn)`, `ui.group(fn)`, `ui.indent(w, fn)`, and `ui.scroll(id, w, h, fn)`) open and close Dear ImGui scopes automatically. Value controls return the updated values and a `changed` boolean. Buttons return a single boolean that indicates a click.

Small tensors render inline through `ui.image(id, data, opts?)`, which accepts a `TensorData` table or a flat number array with dimensions. The function maps scalar values through a built-in colormap into RGBA8 pixels. It returns a read-only `ImageInput` table with hover, click, drag, modifier, and zero-based `tex_x` and `tex_y` texel coordinates.

Labeled `ui.slider`, `ui.slider_int`, and `ui.range` controls align across stacked rows in the C++ binding. When a label does not start with `##`, the binding draws one left label column in `theme.secondary` and an aligned track. It places the formatted monospace readout in `theme.text` at a fixed right column outside the track handle. In a narrow row, the track gives the width that the complete value needs. When the track would be smaller than its handle, the row does not show the value. Long labels truncate cleanly with an ellipsis and show the full label in a hover tooltip. Controls with `##` labels keep bare tracks for custom layouts. The `ui.field_row(label, value_text?, fn)` helper wraps custom controls inside those exact label, control, and value columns.

The controls of `ui.row(fn)`, and the controls that `ui.same_line()` puts beside another item, share a line while they fit. A control fits when it ends before the edge of its panel or its table column. A control that does not fit beside the item before it starts a new line, at the left edge of its row. A control that is wider than the panel stands alone on its line. The items of `ui.segmented` and `ui.tabs` then continue on the next line, and the label of `ui.segmented` is the last of these items. A text keeps its place, because its length often changes with the data, and the items below it must not move. Plots, canvases, images, tables, scroll regions and `ui.dummy` keep their place too, because the script gives their width.

`ui.row`, `ui.column` and `ui.group` put their items in a block. When a block stands beside an item and its first item is a control, this control decides. If it does not fit there, the whole block moves to a new line. In each other case the block keeps its place, and the later controls of the block wrap from the left edge of the block. The panel cuts a single control that is wider than the space from this edge to the edge of the panel. To show such a control complete, put it first in the block, take it out of the block, or give it a smaller width, for example with `ui.set_next_width(w)`.

A line of text that does not wrap ends at the visible edge of its panel or its table column. This is each `ui.text_mono` line, and a `ui.text` or `ui.text_muted` line in a row or after `ui.same_line()`. When the edge cuts the line, it ends with an ellipsis, and its tooltip shows the full line. `canvas.text` follows the same rule at the visible edges of its canvas, without a tooltip. A word can lose its end. A number shows whole or not at all, because a cut number states another value. A part of the line is a number when the first of its letters and digits is a digit, as in `21.3%`, `(40%)` or `32x26x26`. The item keeps the size of the full line, thus the layout does not change, and `clipped_text` still reports the line. The rule covers each level text that stands partly in the visible area, whatever its alignment is. It looks at one text at a time, thus a piece gives two texts on one line their own room.

A piece that divides a row gives a text its part as the argument `width` of `ui.text`, `ui.text_muted` or `ui.text_mono`, in points. The text then does not wrap. It ends at this width, or at the visible edge when that is nearer, with the same rule and the same tooltip. The item is not wider than the width. `clipped_text` does not report a cut at the width, because the piece chose it. With a width of 0 or less, the text does not show.

<!-- BEGIN checked ui_luau calls ui -->
| Module | Group | Function Signature | Behavior |
|---|---|---|---|
| `ui` | Layout | `ui.row(fn)` | Places child calls inside a horizontal flow group |
| `ui` | Layout | `ui.same_line(offset?, spacing?)` | Places the next item on the current line with optional offset and gap |
| `ui` | Layout | `ui.column(fn)` | Groups child calls inside a vertical block |
| `ui` | Layout | `ui.group(fn)` | Wraps child calls in an `ImGui::BeginGroup` / `EndGroup` block |
| `ui` | Layout | `ui.field_row(label, fn) or ui.field_row(label, value_text?, fn)` | Aligns a custom control inside one left label column, control track, and optional right monospace value column |
| `ui` | Layout | `ui.separator()` | Draws a 1 px horizontal Sternbild rule across the content width |
| `ui` | Layout | `ui.spacing()` | Adds vertical item spacing |
| `ui` | Layout | `ui.dummy(w, h)` | Reserves an empty layout box of width `w` and height `h` |
| `ui` | Layout | `ui.indent(w, fn)` | Indents child calls by `w` logical pixels and restores indent on return |
| `ui` | Layout | `ui.disabled(disabled, fn)` | Disables the controls in `fn` when `disabled` is true |
| `ui` | Layout | `ui.set_cursor_pos(x, y)` | Sets the cursor position in logical pixels from the top left of the panel or active area |
| `ui` | Layout | `ui.cursor_pos() -> (number, number)` | Returns the cursor position relative to the panel or active area |
| `ui` | Layout | `ui.set_next_width(w)` | Sets the width of the next item that accepts a width |
| `ui` | Layout | `ui.text_width(text, mono?) -> number` | Measures text in the UI or monospace font |
| `ui` | Layout | `ui.frame_height() -> number` | Returns the frame height for a control |
| `ui` | Layout | `ui.text_line_height() -> number` | Returns the height of one line of text |
| `ui` | Layout | `ui.item_hovered(allow_disabled?) -> boolean` | Reports whether the pointer is over the last item, with an option to include disabled items |
| `ui` | Layout | `ui.item_deactivated_after_edit() -> boolean` | Reports whether the last item became inactive after an edit |
| `ui` | Layout | `ui.scroll(id, w, h, fn)` | Opens a clipped scrollable child region with scoped ID `id` |
| `ui` | Layout | `ui.area(id, x, y, w, h, fn) or ui.area(id, x, y, w, h, opts?, fn)` | Places a clipped child region by panel fractions with optional z-order and style |
| `ui` | Layout | `ui.begin_table(id, cols, flags?) -> boolean` | Starts a Sternbild booktabs table with `cols` columns |
| `ui` | Layout | `ui.table_setup_column(label, width?)` | Configures a column header and optional width inside an open table |
| `ui` | Layout | `ui.table_headers_row(swatches?)` | Draws the header row for configured table columns with optional color swatches |
| `ui` | Layout | `ui.table_source_rows(source, opts?)` | Draws the visible rows from a bound source in the open table |
| `ui` | Layout | `ui.table_next_row()` | Advances to the next row inside an open table |
| `ui` | Layout | `ui.table_next_column() -> boolean` | Advances to the next column inside an open table |
| `ui` | Layout | `ui.end_table()` | Closes an open table |
| `ui` | Layout | `ui.tabs(id, items, current?) -> (number, boolean)` | Draws a tab strip from `items` and returns `(1_based_index, changed)` |
| `ui` | Layout | `ui.begin_tab_bar(id) -> boolean` | Opens a tab bar container with scoped ID `id` |
| `ui` | Layout | `ui.begin_tab_item(label) -> boolean` | Opens a tab item and returns `true` when selected |
| `ui` | Layout | `ui.end_tab_item()` | Closes an active tab item |
| `ui` | Layout | `ui.end_tab_bar()` | Closes an open tab bar |
| `ui` | Layout | `ui.collapsing_header(label, default_open?) -> boolean` | Draws a collapsible section header and returns its open state |
| `ui` | Layout | `ui.avail_size() -> (number, number)` | Returns available content width and height in logical pixels |
| `ui` | Widgets | `ui.text(text, width?)` | Draws primary parchment text in the UI font, on one line that ends at `width` when it is given |
| `ui` | Widgets | `ui.text_muted(text, width?)` | Draws secondary muted text for metadata and labels |
| `ui` | Widgets | `ui.text_mono(text, width?)` | Draws tabular monospace text in the mono font |
| `ui` | Widgets | `ui.button(label, width?, height?) -> boolean` | Draws a square button and returns `true` on click |
| `ui` | Widgets | `ui.small_button(label) -> boolean` | Draws a compact inline button and returns `true` on click |
| `ui` | Widgets | `ui.checkbox(label, value) -> (boolean, boolean)` | Draws a checkbox and returns `(next_value, changed)` |
| `ui` | Widgets | `ui.toggle(label, value) -> (boolean, boolean)` | Draws a two-state toggle switch and returns `(next_value, changed)` |
| `ui` | Widgets | `ui.slider(label, value, min, max, opts?) -> (number, boolean)` | Draws an aligned float slider field row (or bare track for `##` labels) and returns `(next_value, changed)` |
| `ui` | Widgets | `ui.slider_int(label, value, min, max, opts?) -> (number, boolean)` | Draws an aligned integer slider field row (or bare track for `##` labels) and returns `(next_value, changed)` |
| `ui` | Widgets | `ui.range(label, lo, hi, min, max, opts?) -> (number, number, boolean)` | Draws an aligned dual-handle range field row (or bare track for `##` labels) and returns `(lo, hi, changed)` |
| `ui` | Widgets | `ui.input_text(label, value, opts?) -> (string, boolean)` | Draws a bounded text input and returns `(next_text, changed)` |
| `ui` | Widgets | `ui.combo(label, current, items) -> (number, boolean)` | Draws a dropdown selector and returns `(1_based_index, changed)` |
| `ui` | Widgets | `ui.segmented(label, current, items) -> (number, boolean)` | Draws a segmented button strip and returns `(1_based_index, changed)` |
| `ui` | Widgets | `ui.selectable(label, selected) -> boolean` | Draws a selectable row item and returns `true` on click |
| `ui` | Widgets | `ui.progress_bar(fraction, label?)` | Draws a progress bar from `0.0` to `1.0` with optional overlay text |
| `ui` | Widgets | `ui.scan_progress() or ui.scan_progress(completed, total)` | Reports scan progress with or without a known total |
| `ui` | Widgets | `ui.tooltip(text)` | Shows a hover tooltip attached to the previous item |
| `ui` | Widgets | `ui.image(id, source, opts?) -> ImageInput or ui.image(id, values, width, height, opts?) -> ImageInput` | Draws a colormapped 2-D tensor or array image and returns read-only pointer and texel input |
<!-- END checked ui_luau calls ui -->

### ImPlot Charts and 2-D Vector Surface

The `plot` module wraps ImPlot directly and applies Sternbild color tokens and the Sternbild UI font automatically. On `plot.begin`, the backend pushes `ground`, `rule_faint`, `rule`, `secondary`, `plate`, `text`, a Sternbild series colormap from `line`, and `ui_font` at `ui_size`. `plot.finish` and `UiCheckpoint` pop those colors, style values, colormap, and font stacks cleanly.

A script calls `plot.begin(title, opts?)`, emits series calls only when it returns `true`, and closes the plot with `plot.finish()`. Pass point arrays to `plot.line` as Luau tables of numbers. The runtime counts plot points per frame and reserves memory for plots when a backend is active. `plot.heatmap` draws a 2-D `TensorData` matrix or flat array with row `0` at the top (`y_max`) and the last row at `y_min`. Over `[0, cols]` by `[0, rows]`, plot coordinate `(px, py)` maps to `col = floor(px)` and `row = rows - 1 - floor(py)`.

Interactive plot queries and tools let scripts inspect and edit coordinates inside an open plot. `plot.clicked(button?)` and `plot.double_clicked(button?)` return click status with plot coordinates, and `plot.limits()` returns the visible axis bounds. `plot.drag_line_x`, `plot.drag_line_y`, `plot.drag_point`, and `plot.drag_rect` expose ImPlot drag handles that return updated coordinates and a `changed` boolean. Scripts convert between data and screen space with `plot.plot_to_pixels` and `plot.pixels_to_plot`. The `plot.draw_*` functions stay available as aliases that paint clipped marks in screen pixels.

The `canvas` module provides a 2-D vector surface on the GPU over Dear ImGui `ImDrawList` (`caliper_ui::VectorSurface`). A script opens a standalone surface with `canvas.begin(id, w, h)` to get local `(0, 0)` to `(w, h)` pixel coordinates. Inside `plot.begin`..`plot.finish` and `scene.begin`..`scene.finish`, Caliper binds an active `VectorSurface` automatically without a `canvas.begin` call. In all three scopes, scripts call the full `canvas` vector, path, curve, transform, text, image, pointer, and hit-test API. Shapes with an `id` option enter analytical hit tests in painter order through `canvas.hit()`, `canvas.finish()`, and next-frame `CanvasInput.hit`. Scripts that need legacy screen-origin coordinates call `canvas.reserve(id, w, h)` to receive `(CanvasRect, CanvasInput)`, and every surface shares `canvas.input()` and `canvas.local_pointer()`.

Each `CanvasInput` and `CanvasLocalPointer` table stays frozen and read-only. Scripts can change state through calls such as `state.set`, `picks.select`, `picks.hover` and `cmd.run`. Every `canvas.*` call clips to the intersection of the active surface box and the panel content rectangle. Inside `plot.begin`, the surface clips to the inner plot rectangle, and `plot.finish()` flushes it and caches the hit ID. Inside `scene.begin`, the surface draws on the clipped overlay channel above the GPU texture, and `scene.finish()` flushes it. While hovered, a standalone canvas claims wheel keys through `SetItemKeyOwner`, thus wheel input targets the canvas instead of an outer `ui.scroll` region. In Caliper Web, `web_input.cpp` pairs `setPointerCapture` with `window` fallback listeners, and drags that cross the `<canvas>` boundary end cleanly.

Draw, transform, path, space, and query calls on `canvas` require an open `canvas.begin`, `canvas.reserve`, `plot.begin`, or `scene.begin` scope. `canvas.text_size` works outside any scope, and `canvas.finish` returns `nil` when no standalone canvas is open. Calls to `canvas.begin`, `canvas.reserve`, or `canvas.finish` inside `plot.begin` or `scene.begin` raise `program.ui_error`. A non-tooltip `ui.*` or `plot.begin` call inside `canvas.begin` also raises `program.ui_error`. An unknown option key, an invalid `rule`, `join`, `cap`, or `space` string, or an out-of-range float argument raises `program.ui_error`.

#### Unified Coordinate Spaces

The `CoordSpace` type selects how `canvas.*` coordinates map into surface-local pixels: `"pixels"`, `"plot"`, or `"world"`. Every scope starts in `"pixels"`, where `(0, 0)` is the top-left corner of the standalone canvas, inner plot rectangle, or scene viewport. A script changes the active space with `canvas.set_space(space)`, reads it with `canvas.get_space()`, or applies a temporary space with `canvas.with_space(space, fn)`. `canvas.with_space` restores the previous space on normal return and error unwind, and `plot.finish()` or `scene.finish()` resets the space to `"pixels"`.

Scripts can also override the active space per call through `space` and optional `z` (default `0.0`) on `FillOpts`, `StrokeOpts`, `CanvasTextOpts`, and `ImageOpts`. In `"plot"` space, valid only inside `plot.begin`, coordinates map through `ImPlot::PlotToPixels` into plot-local pixels. In `"world"` space, valid only inside `scene.begin`, coordinates map through `scene.world_to_pixels` into viewport-local pixels. Path builders (`move_to`, `line_to`, `quad_to`, `cubic_to`, and `arc`) accept optional `z` arguments, and `polygon` and `polyline` accept `{ x, y, z }` vertices. For `circle`, `circle_filled`, `ellipse`, and `ellipse_filled` in `"plot"` or `"world"` space, radii scale in data or world units when `screen_space` is not `true`. A call with `"plot"` outside `plot.begin` or `"world"` outside `scene.begin` raises `program.ui_error`.

<!-- BEGIN checked ui_luau calls plot..canvas -->
| Module | Function Signature | Behavior |
|---|---|---|
| `plot` | `plot.begin(title, opts?) -> boolean` | Opens an ImPlot frame with optional size, axis labels, and flags |
| `plot` | `plot.line(label, ys, style?) or plot.line(label, xs, ys, style?)` | Plots a 1-D or 2-D line from arrays or a bound series source with Sternbild `ImPlotSpec` defaults |
| `plot` | `plot.scatter(label, xs, ys, style?) or plot.scatter(label, source, opts?) or plot.scatter(label, opts)` | Plots scatter markers from paired arrays or a bound source slot with optional mark keys |
| `plot` | `plot.scatter3d(label, source, opts?)` | Draws an ImPlot3D scatter plot from a bound source slot |
| `plot` | `plot.bars(label, values, style?) or plot.bars(label, xs, ys, style?) or plot.bars(label, source, style?) or plot.bars(label, opts)` | Plots vertical or horizontal bars from arrays or a bound source slot with optional mark keys |
| `plot` | `plot.shaded(label, xs, y1, style?) or plot.shaded(label, xs, y1, y2, style?)` | Fills the shaded band between `y1` and `y2` (or a reference line) |
| `plot` | `plot.vline(label, xs, style?)` | Draws vertical reference lines at `xs` |
| `plot` | `plot.hline(label, ys, style?)` | Draws horizontal reference lines at `ys` |
| `plot` | `plot.heatmap(label, source, opts?) or plot.heatmap(label, values, rows, cols, opts?)` | Draws a colormapped 2-D matrix from a tensor or array with row `0` at `y_max` |
| `plot` | `plot.hovered() -> boolean` | Returns `true` when the pointer hovers over the active plot area |
| `plot` | `plot.mouse_pos() -> (number, number)` | Returns pointer coordinates in active plot axis units |
| `plot` | `plot.clicked(button?) -> (boolean, number, number)` | Returns click state and plot coordinates for the given mouse button |
| `plot` | `plot.double_clicked(button?) -> (boolean, number, number)` | Returns double-click state and plot coordinates for the given mouse button |
| `plot` | `plot.drag_line_x(id, x, opts?) -> (number, boolean)` | Draws a vertical drag guide and returns `(next_x, changed)` |
| `plot` | `plot.drag_line_y(id, y, opts?) -> (number, boolean)` | Draws a horizontal drag guide and returns `(next_y, changed)` |
| `plot` | `plot.drag_point(id, x, y, opts?) -> (number, number, boolean)` | Draws a 2-D drag handle and returns `(next_x, next_y, changed)` |
| `plot` | `plot.drag_rect(id, x1, y1, x2, y2, opts?) -> (number, number, number, number, boolean)` | Draws a resizable plot rectangle and returns `(x1, y1, x2, y2, changed)` |
| `plot` | `plot.plot_to_pixels(x, y) -> (number, number)` | Converts plot axis coordinates to screen pixel coordinates |
| `plot` | `plot.pixels_to_plot(px, py) -> (number, number)` | Converts screen pixel coordinates to plot axis coordinates |
| `plot` | `plot.limits() -> PlotLimits` | Returns visible plot axis bounds (`x_min`, `x_max`, `y_min`, `y_max`) |
| `plot` | `plot.draw_line(x1, y1, x2, y2, color, thickness?)` | Alias that draws a line segment on the clipped plot draw list in screen pixels |
| `plot` | `plot.draw_rect(x, y, w, h, color, thickness?)` | Alias that draws a rectangle outline on the clipped plot draw list in screen pixels |
| `plot` | `plot.draw_rect_filled(x, y, w, h, color)` | Alias that draws a filled rectangle on the clipped plot draw list in screen pixels |
| `plot` | `plot.draw_circle(cx, cy, r, color, thickness?)` | Alias that draws a circle outline on the clipped plot draw list in screen pixels |
| `plot` | `plot.draw_circle_filled(cx, cy, r, color)` | Alias that draws a filled circle on the clipped plot draw list in screen pixels |
| `plot` | `plot.draw_text(x, y, text, color, mono?)` | Alias that draws UI or monospace text on the clipped plot draw list in screen pixels |
| `plot` | `plot.finish()` | Flushes the plot vector surface, caches its hit `id`, and closes the ImPlot frame |
| `canvas` | `canvas.begin(id, w, h) -> CanvasInput` | Reserves a clipped 2-D vector surface with local `(0, 0)` origin and returns read-only pointer input |
| `canvas` | `canvas.finish() -> string?` | Flushes the standalone vector surface, caches the final hit `id`, and returns the topmost hit `id` |
| `canvas` | `canvas.hit() -> string?` | Returns the live topmost hit `id` among shapes drawn so far on the active surface |
| `canvas` | `canvas.reserve(id, w, h) -> (CanvasRect, CanvasInput)` | Reserves a legacy screen-origin clipped 2-D box and returns its bounds and read-only pointer input |
| `canvas` | `canvas.input() -> CanvasInput` | Returns the read-only `CanvasInput` snapshot of the active `canvas`, `plot`, or `scene` surface |
| `canvas` | `canvas.local_pointer() -> CanvasLocalPointer` | Returns pointer press, drag, and release coordinates in the current transform space |
| `canvas` | `canvas.drag(id, x, y, opts?) -> (number, number, DragState)` | Runs a host-owned drag on handle `id` with optional axis, path, snap, clamp, and `Escape` cancel |
| `canvas` | `canvas.brush(id, opts?) -> ({ MarkKey }, RegionGestureState)` | Runs a host-owned rectangular brush over registered marks and returns enclosed keys on the same frame |
| `canvas` | `canvas.lasso(id, opts?) -> ({ MarkKey }, RegionGestureState)` | Runs a host-owned freehand polygon lasso over registered marks and returns enclosed keys on the same frame |
| `canvas` | `canvas.mark(key, x, y, opts?) or canvas.mark(x, y, w, h, opts) -> boolean` | The point form registers a mark center `(x, y)` under `key` for brush and lasso tests in the same frame. The rectangle form registers an invisible keyed hit rectangle with automatic Sternbild highlight and returns the hit status. |
| `canvas` | `canvas.set_space(space)` | Sets the active `CoordSpace` (`"pixels"`, `"plot"`, or `"world"`) for subsequent draw calls |
| `canvas` | `canvas.get_space() -> CoordSpace` | Returns the active `CoordSpace` of the current surface |
| `canvas` | `canvas.with_space(space, fn)` | Runs `fn` under `space` and restores the previous `CoordSpace` on exit or error |
| `canvas` | `canvas.push_transform()` | Saves the current 2-D affine transform onto the transform stack (at most 64 deep) |
| `canvas` | `canvas.pop_transform()` | Restores the previous 2-D affine transform from the transform stack |
| `canvas` | `canvas.reset_transform()` | Resets the current transform to the root canvas origin and keeps stack depth unchanged |
| `canvas` | `canvas.translate(dx, dy)` | Post-multiplies the active transform by a local translation |
| `canvas` | `canvas.rotate(radians)` | Post-multiplies the active transform by a rotation in radians |
| `canvas` | `canvas.scale(sx, sy?)` | Post-multiplies the active transform by non-uniform or uniform scale factors (`sy = sx` when omitted) |
| `canvas` | `canvas.to_local(sx, sy) -> (number, number)` | Maps screen pixel coordinates through the inverse of the current transform |
| `canvas` | `canvas.to_screen(lx, ly) -> (number, number)` | Maps local coordinates through the current transform into screen pixel coordinates |
| `canvas` | `canvas.begin_path()` | Clears the active vector path builder |
| `canvas` | `canvas.move_to(x, y, z?)` | Starts a new subpath at `(x, y, z?)` in the active space |
| `canvas` | `canvas.line_to(x, y, z?)` | Appends a straight segment to `(x, y, z?)` in the active space |
| `canvas` | `canvas.quad_to(cx, cy, x, y, cz?, z?)` | Appends an adaptively flattened quadratic Bezier curve with optional `"world"` depth values |
| `canvas` | `canvas.cubic_to(c1x, c1y, c2x, c2y, x, y, c1z?, c2z?, z?)` | Appends an adaptively flattened cubic Bezier curve with optional `"world"` depth values |
| `canvas` | `canvas.arc(cx, cy, r, a0, a1, ccw?, z?)` | Appends a circular arc from angle `a0` to `a1` in radians with optional `"world"` depth |
| `canvas` | `canvas.close_path()` | Marks the current subpath closed for fill and closed-stroke joins |
| `canvas` | `canvas.fill(color, opts?)` | Triangulates and fills the current path with `nonzero` or `evenodd` winding and optional `id` or `space` |
| `canvas` | `canvas.stroke(color, thickness?, opts?)` | Strokes the current path with configurable `join`, `cap`, `miter_limit`, `screen_space`, `space`, and `id` |
| `canvas` | `canvas.polygon(points, color, opts?)` | Fills a simple or concave polygon from `{ { x, y } }`, `{ { x, y, z } }`, or flat numbers |
| `canvas` | `canvas.polyline(points, color, closed?, thickness?, opts?)` | Strokes an open or closed polyline from 2-D, 3-D, or flat points with optional `StrokeOpts` |
| `canvas` | `canvas.line(x1, y1, x2, y2, color, thickness?, opts?)` | Draws an anti-aliased line segment with optional `StrokeOpts` |
| `canvas` | `canvas.bezier_cubic(x0, y0, c1x, c1y, c2x, c2y, x3, y3, color, thickness?, opts?)` | Strokes a cubic Bezier curve with optional `StrokeOpts` |
| `canvas` | `canvas.bezier_quad(x0, y0, cx, cy, x2, y2, color, thickness?, opts?)` | Strokes a quadratic Bezier curve with optional `StrokeOpts` |
| `canvas` | `canvas.rect(x, y, w, h, color, thickness?, opts?)` | Draws a square-cornered rectangle outline with optional `StrokeOpts` |
| `canvas` | `canvas.rect_filled(x, y, w, h, color, opts?)` | Draws a filled square-cornered rectangle with optional `FillOpts` |
| `canvas` | `canvas.rounded_rect(x, y, w, h, r, color, thickness?, opts?)` | Draws a rounded rectangle outline with corner radius `r` |
| `canvas` | `canvas.rounded_rect_filled(x, y, w, h, r, color, opts?)` | Draws a filled rounded rectangle with corner radius `r` |
| `canvas` | `canvas.circle(cx, cy, r, color, thickness?, opts?)` | Draws a circle outline with optional `StrokeOpts` |
| `canvas` | `canvas.circle_filled(cx, cy, r, color, opts?)` | Draws a filled circle with optional `FillOpts` |
| `canvas` | `canvas.ellipse(cx, cy, rx, ry, color, thickness?, opts?)` | Draws an ellipse outline with semi-axes `rx` and `ry` |
| `canvas` | `canvas.ellipse_filled(cx, cy, rx, ry, color, opts?)` | Draws a filled ellipse with semi-axes `rx` and `ry` |
| `canvas` | `canvas.text(x, y, text, color, mono_or_opts?)` | Draws transformed, aligned text in the Sternbild UI or monospace font |
| `canvas` | `canvas.text_size(text, mono_or_opts?) -> (number, number)` | Measures local text width and height for the selected font and size |
| `canvas` | `canvas.image(x, y, w, h, source, opts?) or canvas.image(x, y, w, h, values, img_w, img_h, opts?)` | Draws a colormapped 2-D tensor or array image inside the clipped box under the active transform |
<!-- END checked ui_luau calls plot..canvas -->

#### Vector Canvas Pattern

This `--!strict` script combines `canvas.begin`, nested transforms, hit-tested Bezier curves, host-owned `canvas.drag`, and `cmd.run("run.eval", ...)`.

```luau
--8<-- "examples/luau/curve.luau"
```

### Native Source Plots

Source plots keep large arrays in native memory. `plot.line(label, slot, style)` reads the paired coordinates of a series source directly. Use a `PlotSpec` variable for the style argument. One plot call copies at most `1,048,576` rows of a source into native vectors (`kPlotPointsMax`). Source table rows use the table row guard.

`sources.series_bounds(slot, x_log?, y_log?)` returns the paired row count and finite bounds for each axis. A logarithmic axis excludes values at or below zero. The result has `count`, `x_min`, `x_max`, `y_min`, and `y_max` fields. An axis without valid values has no bounds. `sources.series_nearest(slot, x)` returns the coordinates of the nearest finite sample, or two nil values for an empty source.

`plot.scatter3d(label, slot, opts)` draws a complete ImPlot3D plot through the Caliper renderer. It needs no GPU scene provider. Native and WebAssembly hosts use the same normalized box, orthographic projection, and square markers. Each axis has independent data limits, and `fit = true` resets these limits after a data change. The plot retains its rotation across refits.

The options include `width`, `height`, `x_label`, `y_label`, `z_label`, and `fit`. The `x`, `y`, `z`, `color_col`, and `size_col` fields select source columns by name or one-based index. The `color` field supplies a uniform packed RGBA value. The `size` field supplies the marker diameter in pixels before the square-marker factor of `1 / sqrt(2)`. A size column multiplies this value for each point.

Source scatter calls with `PlotSpec` retain linked picks. Stock panels use native square markers through `color_col`, `size_col`, and `size`. Both paths use the shared point guard. Source lines also register their explicit keys for brush and lasso selection.

### GPU Scene Views

The `scene` module embeds GPU viewports inside a `ui` panel in Caliper App and Caliper Web. A script opens a viewport with `scene.begin(id, w, h, opts?)`, draws content when it returns `true`, and closes it with `scene.finish()`. Width or height values at or below `0` fill the available panel space, with a minimum of `1` logical pixel. One viewport renders Luau GPU batches, `[draw]` programs on that `ui` panel, or an external scene panel. In Caliper App, `state.set` and `cursor.*` update embedded `[draw]` shaders on the same frame, while Caliper Web applies `cursor.*` on the next frame.

Inside an open viewport, `scene.points(id, opts)` renders GPU point clouds through `points@1`, and `scene.lines(id, opts)` renders segments or strips through `lines@1`. Both calls cache a digest per `id` and skip GPU uploads when positions, colors, radii, and options stay unchanged. When a later frame omits a previous `id`, `scene.finish()` removes that batch automatically. Pass `opts.program` to draw one `[draw]` program, or omit it to draw all `[draw]` programs on that panel. Pass `opts.panel` to borrow a scene panel outside `[layout]`, or pass `opts.live_scene` for a live scene. Both `opts.panel` and `opts.live_scene` require a live Caliper App window and render placeholders in Caliper Web and single-panel `panel.render`.

By default, a viewport uses a 2-D `pan_zoom` camera with Cartesian `y_down = false`, center `(0, 0)`, and `half_height = 1.25`. Set `opts.camera = "orbit"` for 3-D orbit, or set `opts.lock_view = true` to lock the initial camera. In 3-D orbit, `opts.up` names the up axis, which is `"y"` by default or `"z"`. When `opts.interactive` is `true` (the default), pointer drags and wheel motion move the viewport camera. Host gestures (`canvas.drag`, `canvas.brush`, and `canvas.lasso`) suppress left-drag camera motion automatically, while `opts.interactive = false` locks camera input for raw `scene.input()` loops.

`SceneInput.x`, `SceneInput.y`, `scene.world_to_pixels`, `scene.pixels_to_world`, and `scene.draw_*` all use viewport-local logical pixels (`0..w`, `0..h`), while `scene.rect()` returns panel placement. `scene.begin` also binds an active `VectorSurface` on the clipped overlay channel above the GPU texture. Scripts thus call `canvas.*` in `"pixels"` or `"world"` space and read `canvas.hit()`, while `scene.draw_*` stays as a viewport-local alias.

Both `scene.input()` and `scene.finish()` return a frozen `SceneInput` table with pointer state, mouse buttons, modifiers, `pick`, and `hover_pick`. When a click resolves on the GPU, `inp.pick` holds a `PickData` table for one frame (`if inp.pick then`), then returns to `nil`. A `scene.points` or `scene.lines` hit sets `entity` to `id`, zero-based `index` and `row_id`, and hit coordinates `x`, `y`, and `z`. A hit on a `[draw]` program sets `program`, zero-based `item` and `index`, `step`, and decoded `fields`. While the pointer stays over the viewport, 30 Hz GPU queries update `inp.hover_pick` and clear it to `nil` on miss or exit. Nested `scene.begin` calls, `ui.begin_table` inside `scene.begin`, calls inside `plot.begin`, or stray `scene.*` calls raise `program.ui_error`, and `UiCheckpoint` unwinds open viewports.

<!-- BEGIN checked ui_luau calls scene -->
| Module | Function Signature | Behavior |
|---|---|---|
| `scene` | `scene.begin(id, w, h, opts?) -> boolean` | Opens a GPU scene viewport with optional camera, source, and interaction options |
| `scene` | `scene.points(id, opts)` | Submits a GPU point cloud through `points@1` |
| `scene` | `scene.lines(id, opts)` | Submits a GPU segment or strip batch through `lines@1` |
| `scene` | `scene.rect() -> CanvasRect` | Returns the panel screen rectangle (`x`, `y`, `w`, `h`) of the open viewport |
| `scene` | `scene.input() -> SceneInput` | Returns the frozen pointer (`0..w`, `0..h`) and GPU pick snapshot of the open viewport |
| `scene` | `scene.world_to_pixels(x, y, z?) -> (number, number)` | Projects world coordinates into viewport-local logical pixels (`0..w`, `0..h`) |
| `scene` | `scene.pixels_to_world(px, py, z?) -> (number, number, number)` | Unprojects viewport-local logical pixels (`0..w`, `0..h`) onto world plane `z` (default `0`) |
| `scene` | `scene.draw_line(x1, y1, x2, y2, color, thickness?)` | Alias that draws a clipped 2-D line above the GPU texture in viewport-local pixels |
| `scene` | `scene.draw_rect(x, y, w, h, color, thickness?)` | Alias that draws a clipped rectangle outline above the GPU texture in viewport-local pixels |
| `scene` | `scene.draw_rect_filled(x, y, w, h, color)` | Alias that draws a clipped filled rectangle above the GPU texture in viewport-local pixels |
| `scene` | `scene.draw_circle(cx, cy, r, color, thickness?)` | Alias that draws a clipped circle outline above the GPU texture in viewport-local pixels |
| `scene` | `scene.draw_circle_filled(cx, cy, r, color)` | Alias that draws a clipped filled circle above the GPU texture in viewport-local pixels |
| `scene` | `scene.draw_text(x, y, text, color, mono?)` | Alias that draws clipped UI or monospace text above the GPU texture in viewport-local pixels |
| `scene` | `scene.finish() -> SceneInput` | Flushes the overlay vector surface, renders the GPU texture beneath overlays, and returns frozen `SceneInput` |
<!-- END checked ui_luau calls scene -->

```luau
--8<-- "examples/luau/scene.luau"
```

### Free Fractional Layout

`ui.area(id, x, y, w, h, opts?, fn)` places a child region by fractions of the active panel or parent area. The runtime maps `x`, `y`, `w`, and `h` to pixel bounds and clamps each extent to at least `1` pixel. The callback runs synchronously in a clipped child window of Dear ImGui, thus local variables and `state.set` calls update in the same frame. Before the child window opens, the backend saves the parent cursor state, and after the window closes, it restores that state. As a result, a `(0, 0, 1, 1)` area adds no scrollbars to the parent panel.

Inside `fn`, `ui.avail_size()` reports the inner area dimensions after padding, and nested `ui.area` calls use the parent area as their coordinate box. The optional `AreaOpts` table sets draw order, background fill, border stroke, inner padding, scroll mode, and pointer input. At the end of the panel draw, the runtime sorts sibling areas by `(order, sequence)` and writes `BeginOrderWithinParent` on each child window. Both draw submission and pointer hit tests then follow `order`, with later calls placed above earlier calls on equal `order`. When `interactive` is `false`, the runtime passes `ImGuiWindowFlags_NoInputs`, thus pointer events pass through the area to lower regions.

An area can hold widgets, a `canvas`, a `plot`, or a GPU `scene`, thus a `scene` or `plot` can sit over a `canvas`. Because every child window draws above the base panel, two stacked surfaces both sit inside `ui.area` blocks with explicit `order` values. The runtime rejects `ui.area` inside an open `canvas.begin`, `plot.begin`, or `scene.begin` scope with `program.ui_error`. The runtime also rejects unclosed `canvas`, `plot`, `scene`, table, or tab scopes on exit and caps area depth at `32` levels (`piece_ui_area_depth_max`). Each area pushes its own text region, thus layout checks verify text overlap inside each region without false alerts across layers.

<!-- BEGIN checked ui_luau area -->
| Option | Type | Default | Behavior |
|---|---|---|---|
| `order` | `number?` | `0` | Sets sibling draw order and pointer hit priority (higher values sit in front) |
| `bg` | `number?` | `nil` | Fills the area rectangle with a packed `RGBA8` color before `fn` runs |
| `border` | `boolean?` | `false` | Draws a 1 px border in Sternbild `rule` color around the area bounds |
| `padding` | `number?` | `0` | Applies uniform inner padding to the child window in logical pixels |
| `scroll` | `boolean?` | `false` | Enables scrollbars and wheel scroll inside the area when `true` |
| `interactive` | `boolean?` | `true` | Passes pointer and keyboard input through to lower areas when `false` |
<!-- END checked ui_luau area -->

```luau
--8<-- "examples/luau/areas.luau"
```

### Source-Bound Views

Caliper Web receives raw tensor bytes separately from the bounded Luau arrays.
Each raw tensor can contain up to 24 MiB before base64 encoding.
This size follows the browser decoder limit of 32 MiB per encoded source.
A tensor with 1,000,000 rows and three `f32` columns uses 12,000,000 bytes.

Large tensors and point clouds move straight from host storage to the GPU and never enter the Luau heap. A script passes a slot name instead of a Luau array to `ui.image`, `canvas.image`, `plot.heatmap`, `scene.points`, or `scene.lines`. `UiFrameInput` exposes a `source_resolver` callback in C++ that reads `PanelData` tensors, tabular slots, and `StepHistory` resources without copy into Luau. The source-view gallery checks a `1024x1024` activation map and a `1,000,000`-point cloud with VM heap below `2 MiB`. An optional benchmark compares their frame times with the 60 Hz display period.

For `scene.points` and `scene.lines`, set `opts.source` to a bound slot and omit `xs` and `ys`. Select columns by 1-based index or name through `x`, `y`, `z`, `color_col`, and `size_col` (`ColumnRef`). When a script omits `x` or `y`, `UiSceneHost` uses column `"x"` or `"y"`, or defaults to columns `1` and `2`. Pass `colormap`, `vmin`, and `vmax` to run any of the 16 built-in colormaps on the GPU. `UiSceneHost` keys the batch cache by source metadata in O(1) time and skips copies on unchanged frames. On a hit, `PickData` sets `entity` and `space` to the source ID and sets `index` and `row` to the zero-based row.

For `ui.image`, `canvas.image`, and `plot.heatmap`, pass a source slot string as the data argument. `UiSceneHost` caches a storage buffer of `f32` values per source version and runs `cs_colormap_texture` into a cached `RGBA8Unorm` texture. When `min`, `max`, or `colormap` changes, the GPU re-runs the colormap pass with zero CPU upload. When a cell covers at least one physical pixel, the draw list enables `DrawCallback_SetSamplerNearest` for sharp texel edges. In headless CPU tests with no GPU backend, `UiPanelHost` falls back to a cached `ImTextureData` upload.

Every source-bound image mark derives its pick key from the zero-based texel index (`tex_y * width + tex_x`). `ImageInput` returns `tex_x`, `tex_y`, `index`, `space`, `hover_pick`, and `pick` on hover or click. Source-bound `canvas.image` and `plot.heatmap` marks also emit frame hover picks and, unless `selectable` is `false`, click picks. `analyze_ui_piece` records the slot names that it can resolve in `UiPieceAnalysis::sources_read`. When `blueprint.check` replays gestures, it uses these names to track panel dependencies across links.

The [option records](#option-and-record-types) list the fields for each scene batch. For points, you can set `size` or select a column with `size_col`. For lines, you can set `width` and `strip`.

<!-- BEGIN checked ui_luau views -->
| Function | Source-Bound Signature | GPU Path and Pick Key |
|---|---|---|
| `ui.image` | `ui.image(id, source, opts?) -> ImageInput` | Cached `cs_colormap_texture` or RGB/RGBA texture, with `index = tex_y * width + tex_x` and `space = source_id` |
| `plot.heatmap` | `plot.heatmap(label, source, opts?)` | Cached GPU texture through `ImPlot::PlotImage` with live-zoom nearest sampler and texel hover and click picks |
| `canvas.image` | `canvas.image(x, y, w, h, source, opts?)` | Cached GPU texture inside vector canvas with nearest sampler and texel hover and click picks |
| `scene.points` | `scene.points(id, opts: ScenePointsOpts)` | O(1) cached `points@1` batch up to `4,194,304` points, with `index = row` and `space = source_id` |
| `scene.lines` | `scene.lines(id, opts: SceneLinesOpts)` | O(1) cached `lines@1` batch up to `4,194,304` vertices, with `index = row` and `space = source_id` |
<!-- END checked ui_luau views -->

```luau
--8<-- "examples/luau/heatmap.luau"
```

### Host Loading Gate

Caliper presents each view as one complete frame. The C++ host checks every panel binding and every published resource of its draw programs. Each timed source supplies its latest complete publication at or before the cursor step. Static sources have no step stamp and serve every step. A UI piece can request an evaluation when its bound `live:eval.*` source has no result at or before the cursor.

An absent evaluation result returns nil before the first complete frame. After one, Caliper App retains the complete on-demand input set until its replacement is complete. A scalar history snapshot supplies one series sample at its recorded step.

When you open a project or an instrument, Caliper App identifies the selection in the next frame. The loading surface covers the work area until the visible panels have a complete frame. The surface uses the same colors, type, and activity mark as the panel controls.

The title of a UI panel shows the step of the data in the frame that the panel shows. It shows the step while the cursor follows the run, at a held cursor, and after the run ends. A panel without data of a step shows none. A tab bar shows the step for its open tab. The app window and the browser page use the same title.

A title shows the whole step or no step, because a cut number states another step. In a narrow title, the text after the step gives way first, and then the name of the panel gets an ellipsis. When the whole step has no room, the title shows only the name. The names in a tab bar are controls, thus they keep their width and the step goes first.

After the first complete frame, a cursor move, scrub, new step, or tab selection keeps that frame until its replacement is complete. When the kept frame belongs to another step than the cursor step, the title strip of the panel shows a wait dot, the step of the kept frame and the current stage from the first held frame. A narrow strip drops the stage counts first and then the stage, but never the step. A panel without a title strip shows the same mark in its bottom right corner, and the browser shows it there too. While a script draws across display frames, the [panel controls](#panel-controls) replace this mark, and they do not show the step. While a live run is followed, a newer step that is still arriving leaves the frame unmarked, because that is the normal flow. While a notice shows in the title strip, such as a refused command, a held panel shows no held mark. The page covers the instrument with one loading surface until the first frame in which no visible panel waits for its first complete frame. An empty state, an error card, Source Unavailable and a refusal are complete answers, and a control does not count. After that frame, the page does not cover the instrument again. A panel without a frame, such as a panel that a tab shows for the first time, shows its own loading surface, and the other panels keep full strength. Another run or another instrument starts again from the page cover, and no frame of the old run or instrument stays. While a loader keeps the session busy, a panel keeps its frame, or shows its loading surface when it has no frame yet. An unavailable source or a cursor before the retained history removes the held frame and restores the loading surface.

Each stage has a name. A stage can also report a completed count and a total. For example, the interface stage counts pieces, and the transfer stage counts distinct sources. Two panels that use the same source count it once. A step wait shows the current step. Caliper App shows a target only when the run supplies one.

A scan piece calls `ui.scan_progress(completed, total)` until it has a complete result. An adaptive scan calls `ui.scan_progress()` when later passes depend on earlier results. Caliper sends the evaluation requests and holds the scan display and state writes. The project presents the result after linked panels read the final values.

When the cursor follows a live run, each stage of a scan reads the stored data of the first stage. New steps do not start the scan again. A `run.eval` request uses the model at the step when the run serves the request. Thus the replies of one scan can come from different steps of the model. Pause the run before the scan if all requests need the same model weights.

A piece can test `ctx.can_evaluate` before it starts a model scan. This field is false in a frozen replay and in each page of Caliper Web. Its controls can still use the stored inputs.

A piece can read `ctx.app_evaluates` to learn that the app window evaluates for the page. The browser page of the person shows the instrument of the app window. While the app window draws the panels of that instrument, its pieces act on each state that the page writes. Then `ctx.app_evaluates` is true in the page, and a control that writes a state is of use there. The field is false in the app window itself and in a viewer page. It is also false while the app window shows Home, another file or the graph of Build. A piece tests `ctx.can_evaluate or ctx.app_evaluates` before it disables such a control or says that evaluation is unavailable. It still sends an evaluation only when `ctx.can_evaluate` is true.

A piece can read `ctx.run_state` to learn what the attached run does now. The field holds one of the words of `run.state`: `none`, `running`, `pausing`, `paused`, `stepping` or `finished`. The value `none` means a script is attached but has not made its first step. It also shows after a new attachment until the script sends its controls. An evaluation that a piece sends in this state can fail, and the piece gets no notice of it. Thus a piece sends its evaluations only in another state. The field is nil when no script is attached, and the field is nil after the run's script exits or fails, because Caliper App has no separate state for an ended run. Caliper App reads it in the same frame as the sources. Caliper Web gives the same values with one difference: it sets the field only when the panel's instrument is the open document, so a UI panel of another instrument reads nil there while a run is attached.

A piece can read `ctx.run` to learn which run the frame shows. The field holds the name of the run whose history the frame uses, or an empty text when no run gave data yet. The name changes when another run starts or attaches, also before the first step of that run. It stays the same when the connection to a run is lost and comes back, and when the script of the run ends.

At a new attachment to a stream, Caliper App learns the session only from the server. Until then the shown run stays when it is a session of the same address, thus its steps and its results stay on screen. When the server names the same session, nothing changes. When it names another session, the name changes, and a piece then shows no result of the old run. A server without a session names none, and Caliper App goes on with the steps that it showed before. An attachment to another address changes the name at once.

The bar advances from reported units. If a piece discovers another source, the count changes and the bar holds its previous fill until the new ratio exceeds it. A stage without a total shows a moving mark and elapsed time. A counted stage also shows them when its ratio cannot advance the held fill. Time alone adds no fill.

For each saved instrument, the app uses the stage durations from its last complete cold load on this machine. If the previous load has no duration for a stage, its own measured fraction can advance the bar. The app reads that record once per selection and stores new durations in its local data folder. A canceled load or a wait over retained content keeps the previous record.

A paused run shows how to resume. A finished run offers its final data for inspection, and an ended run shows how to start again. Caliper App can show this state in a strip above a complete view. An unavailable source keeps its recovery instructions.

Caliper holds a complete candidate until its GPU queue completes the uploads. It also checks the renderer status of ImGui textures. Then the complete candidate replaces the surface.

During a live run, the last complete frame stays visible while a new step arrives. Its textures stay immutable until the replacement is ready. The same cache supports recovery after a runaway guard. Only the evaluation requests of a scan can leave an incomplete candidate. Scene previews use private values and cursor history until the complete frame appears.

Retained draw resources stay on the GPU in Caliper App and Caliper Web. Caliper uploads retained versions before the first complete frame. A cursor change selects an existing allocation and does not wait for an upload. Immutable source textures also stay resident while their history owns the source bytes. Ordinary scene draws do not create an upload barrier.

Resident allocations count against `draw.memory_mb` or the UI memory guard. History eviction releases unused versions. Source textures also use the registered cache limits for entries and bytes. A guard breach follows the existing program refusal or recovery path.

Controls remain active when Caliper can retain the complete source input. They read the displayed snapshot while newer data waits. Caliper retains external program resources and uniforms for this frame. Borrowed entity scenes and source buffers without ownership use pixel replay until a complete replacement arrives.

A window moves its cursor before the data of the new step arrives. Caliper App and the browser page of the person send a command and wait for a frame that includes it. A viewer page of Caliper Web asks for a snapshot. During that wait, a script reads one step: `cursor.get()`, `ctx.step` and the sources all belong to the last complete snapshot. Only after `cursor.set` in the same frame does `cursor.get()` return the new cursor.

In Caliper Web, one snapshot request is in flight at most. After each reply, the page requests the newest cursor, and each complete reply replaces the shown data in the order of the requests. The panel states the step of the shown data until the reply for the newest cursor arrives.

In a live piece, the handle of `ui.slider` or `ui.slider_int` follows the pointer on each display frame. The track, number, label and plot stay in the last complete picture. The next draw takes the latest request once, even after release. An older reply cannot move a newer handle. If the script refuses the request, the handle returns to its value in the complete picture.

If the script writes the requested value to the page state that it read for the slider, the handle stays at that value. The number still shows the state that the script read. When the next draw ends, both the handle and the number show the value that the script supplies, even if the previous value returns.

If the script sets the cursor, the handle can show the new step before its data arrives. If the script adjusts the step, the handle follows the adjustment. The slider returns the pending value to the script, but the number still shows the value from the complete picture. When the data arrives or another control moves the cursor, the slider uses the value that the script supplies. This value can differ because a run does not keep each step.

No other control has this rule. Each control keeps its press. A combo or a line of `plot.drag_line_x` shows the shown step after the release and follows with the reply. A range adds each movement of the pointer to the value that the script passes, thus it moves from the shown step. A scrub bar that a script draws on a canvas reads the pointer in each frame and keeps its press too. If the script draws the handle at `cursor.get().step`, the handle follows with the reply. To keep the handle under the pointer, draw it at the position of the pointer during the drag.

A press continues while a panel waits for a source, a snapshot or an upload, and the next script frame reads the input of the wait. The press ends when its content leaves the display. Examples are a hidden panel, an unavailable source, an error card and another application that takes the focus.

While the upload of a registered image or a color map waits, the panel shows its last picture, and the script does not run. The input of this wait stays for the next script frame.

Caliper waits for a new managed run to connect. A training script can announce views during its first step. Caliper waits for these announcements until the script reports another checkpoint or pauses. A declared live source stays pending while its producer can publish. If the producer exits or its program stops or refuses to run, missing data becomes unavailable. Completed snapshots stay available at their published steps.

A script can choose a source during its draw call. If that source is missing and is not an on-demand bound source, Caliper removes the candidate before presentation. Bind every required source in the panel or program declaration. This gives Caliper the complete dependency set before execution.

Borrowed scenes contribute their entity sources to the enclosing gate. Caliper App checks retained program dependencies before the next draw, including programs from borrowed panels. Caliper Web uses the C++ readiness result to retain complete data for ordinary panels.

`blueprint.check` inspects each candidate, and gesture replay checks each captured frame. If any panel still waits for data or reports `partial_frame`, `blueprint.check` returns `ok` as `false`. The `blueprint.lint_partial_frame` code reports a candidate that Caliper cannot retain. The loading gallery covers source arrival, live replacement, unavailable sources, and a scrub through 51 retained steps at 960 by 600 pixels.

### Host Gestures

The C++ runtime owns pointer capture, drag constraints, region selection, and `Escape` cancellation in `src/runtime/interface_engine/ui_gestures.{h,cpp}`. Native targets and `caliper-views.wasm` compile this same gesture store. `canvas.drag`, `canvas.brush`, `canvas.lasso`, and `canvas.mark` work inside `canvas.begin`, `canvas.reserve`, `plot.begin`, and `scene.begin`. Inside `plot.begin`, active host gestures suppress ImPlot pan, box-select, wheel zoom, and double-click fit automatically. Inside `scene.begin`, active host gestures suppress left-drag `SceneView` orbit and pan automatically. `canvas.input()` and `canvas.local_pointer()` remain available for raw pointer loops.

`canvas.drag(id, x, y, opts?)` owns press, grab offset, out-of-bounds capture, release, and `Escape` cancellation for any handle `id`. Set `button = "right"` for an erase stroke. The default is `"left"`. Capture keeps its original button until release or cancellation.

A drag starts when a press on the selected button matches `canvas.hit() == id` or lands within `opts.radius` pixels of `(x, y)`. The runtime stores the pre-drag origin and grab offset, thus the handle never jumps on press. When the user presses `Escape` during a drag, `canvas.drag` returns `(origin_x, origin_y)` with `cancelled = true` and `changed = true`.

`DragOpts` constrains motion in `"pixels"`, `"plot"`, or `"world"` space and defaults to `canvas.get_space()`. Set `axis = "x"` or `"y"` to lock motion along one axis from the press origin. Set `path` to a polyline `{ { x1, y1 }, ... }` to project motion onto segments and report arc-length `t` in `[0, 1]`. Use `min_x`, `max_x`, `min_y`, and `max_y` to clamp coordinates. Use `snap_x`, `snap_y`, or `snap_values` to quantize coordinates or path progress `t`.

`canvas.brush(id, opts?)` and `canvas.lasso(id, opts?)` select marks on the same frame across `canvas`, `plot`, and `scene` scopes. Script-drawn marks register centers through `key` on `FillOpts`, `StrokeOpts`, `CanvasTextOpts`, `ImageOpts`, or `PlotSpec`. Series calls (`plot.scatter`, `plot.bars`, and `plot.line`) also accept `keys`, and scripts can register marks with `canvas.mark` or `opts.marks`. Both gestures filter by optional `key_space` and return `(enclosed_keys, state)` on the same frame. When the user presses `Escape`, the gesture cancels and restores the previous selection. An empty click clears the selection unless `clear_on_click` is `false`.

`canvas.brush` draws a Sternbild selection box (`theme.accent` at `0.14` alpha and a `1 px` `theme.accent` border) unless `opts.draw` is `false`. Inside `plot.begin`, `RegionGestureState.plot_bounds` reports the brushed axis domain. `canvas.lasso` decimates points at `2.0 px` minimum spacing and keeps at most `32,768` vertices (`limits::kGestureLassoVerticesMax`); it drops further points. It tests marks with even-odd point-in-polygon math. Unless `opts.draw` is `false`, `canvas.lasso` paints a closed Sternbild fill with a `theme.ground` halo and a `theme.accent` stroke. Inside `scene.begin`, both gestures also publish `UiRegionGesture` to `UiSceneProvider::stage_region_gesture` for GPU selection passes. Static lint (`ui_lint.cpp`) treats `canvas.drag`, `canvas.brush`, and `canvas.lasso` as first-class continuous gestures.

### Linked Key Spaces

Any mark in `canvas`, `plot`, `ui.image`, or `scene` can carry a `key` inside a named key space. A key is a finite number or a non-empty string (`PickKey`). When a view binds a blueprint source slot, its key space defaults to the root source ID. Its key defaults to the zero-based row or texel index. Two panels that read one source thus share hover and selection with zero script code.

Script-drawn marks accept optional `key`, `keys`, `key_space`, `auto_highlight`, and `selectable` fields on their option tables. When `key_space` matches a bound source slot, the runtime maps it to that root source ID. When no source binds, `key_space` defaults to `"default"`. `canvas.mark(x, y, w, h, opts)` places an invisible keyed hit region over custom drawings.

The center form, `canvas.mark(key, x, y, opts?)`, registers a point for brush and lasso tests. The rectangle form requires `opts.key` and also supports hover, click, and automatic highlights. Both forms and the gestures use `key_space`, with the same source-slot resolution as linked picks.

`BlueprintRuntime` stores shared hover and selection state per key space. It increments `version` on each update or clear. Hover and click hit tests run during `VectorSurface`, `plot`, `image`, and `scene` draws. Live companion panels can read accepted updates on their next eligible draw. In Caliper Web, hover stays local to its mount and the page shares selection updates. Offscreen replay draws the panel under the pointer first, and companion panels can highlight the active key in that frame.

Every view in the same key space highlights active keys automatically with Sternbild tokens (`theme.focus` for hover and `theme.accent` for selection). Set `auto_highlight = false` on a mark option table to suppress automatic highlight while hover and click events stay active. Set `selectable = false` to emit hover events without selection writes on click. Declarative `scene` panels with entities also read active integer keys from shared source spaces.

<!-- BEGIN checked ui_luau functions picks.selection..version -->
| Function | Signature | Behavior |
|---|---|---|
| `picks.selection` | `picks.selection(space_or_panel?) -> PickData?` | Returns active selection for a space or panel, or latest selection when omitted, with `version`, `space`, `key`, and `keys` |
| `picks.hovered` | `picks.hovered(space_or_panel?) -> PickData?` | Returns active hover for a space or panel, or latest hover when omitted, with `version`, `space`, and `key` |
| `picks.select` | `picks.select(target?)` | Sets or clears single-key or multi-key selection from a `PickKey`, `PickTarget` table, or `nil` |
| `picks.hover` | `picks.hover(target?)` | Sets or clears hover in a key space from a `PickKey`, `PickTarget` table, or `nil` |
| `picks.version` | `picks.version(space?) -> number` | Returns the monotonic integer version for one space or the global version when omitted |
<!-- END checked ui_luau functions picks.selection..version -->

```luau
--8<-- "examples/luau/scatter.luau"
```

Key arrays count against the cumulative resource element guard. Each array also retains its `4,096`-entry bound.
Highlight strokes count against the frame host memory guard. A failed frame preserves shared picks and their versions while `UiPanelHost` replays the last good frame.
Furniture modules share the same VM, source aliases, and key spaces as the caller.

### GPU Mask Access

Mask exports, GPU readbacks, and CPU mask construction share an 8 MiB byte guard per panel frame.
The registry marks this allowance as an estimate.
Gesture result keys and lasso coordinates count against the cumulative resource element guard.
A failed frame restores GPU masks and their snapshot versions before `UiPanelHost` replays the last good frame.
`UiSceneHost` retains an immutable script snapshot and a GPU copy during each frame attempt.

A draw piece imports `pick@2` to read the GPU mask for its key space.
Each backend owns one buffer per active key space.
Numeric keys range from zero through 4,194,303.
Each key uses one bit after a four-word header.
The header holds the hovered key, selected count, key capacity, and version.
The released `pick@1` module retains its list of 256 entries.

`pick::hovered(key)` tests the hovered key, and `pick::selected(key)` tests a selection bit in constant time.
Keys outside the buffer capacity return `false`.
`pick::selected_count()` returns the count, and `pick::id(item)` supplies the ID output of a pick pass.
`pick::key(item)` resolves an explicit numeric key for a mark.

`pick::secondary_key(item)` returns the other endpoint key for a line, or `0xffffffffu` when no second key exists.
`scene.lines` highlights match either endpoint key when keys identify vertices.
`pick::color(color, key)` applies the theme hover or selection color.
Hover blends the mark color with the theme color at half strength.
Selection uses the full theme color and takes priority when a key also has hover.
A draw without a shared mask reads an empty selection.

The ID pass runs before the GPU copies the pointer ID into the mask.
The ID image stores item indices, and the copy maps each item to its mark key.
Thus, sparse keys such as `10` and `20` retain their meaning through hover, selection, and script readback.
The final color pass reads that mask on the same queue.
Camera, tensor, and key changes refresh the hit under a stationary pointer.
Brush and lasso passes test projected positions without a depth test.
Thus, selection includes hidden and overlapping marks.
Points use their centers, and lines use their midpoints.
Positions with nonfinite coordinates or positions behind the near plane do not pass the test.

All GPU views on one backend show a changed mask in the gesture frame.
This scope includes instrument panels in Caliper App and views inside one mount in Caliper Web.
Separate browser mounts do not share a backend.
Native canvas and plot highlights use a blocking snapshot in the gesture frame.
Stock `points` panels use this snapshot and retain source row keys after sampling.
Stock `scene` panels share the GPU mask with UI views.
Both stock panels show linked hover and lasso results in the gesture frame.
Browser canvas and plot highlights use the latest completed asynchronous snapshot.
Escape restores the previous region, including an empty selection.
Views retain their mask buffers while their draw resources reference them.
Unused masks retire after one complete frame without a consumer.

### Custom Position Function

A custom draw program declares its position function in `draw.pick` and imports `pick@2`.
The function returns world coordinates in `xyz` and a positive validity flag in `w`.
The function can read the program resources and parameters.
A custom program without this function supports GPU hover and click only.
Use `scene.begin` with `key_space` to bind a custom program to a named space.
Without that option, the draw runtime uses the first bound input.

<!-- fragment: Supply the rest of the piece manifest, including the points resource and the draw pass. -->
```toml
imports = ["pick@2"]

[draw]
pick = { resource = "points", fields = ["index"], position = "item_position" }
```

<!-- fragment: Supply the points buffer and its element type in the draw shader. -->
```wgsl
fn item_position(item: u32) -> vec4<f32> {
    return vec4<f32>(points[item].position.xyz, 1.0);
}
```

### Script Mask Snapshot

`picks.count(space?)` returns the selected count and snapshot version.
`picks.mask(space?)` returns a Luau buffer and the same version, or `nil` when no snapshot exists.
Bit `key & 7` in byte `key >> 3` identifies a selected numeric key.
`picks.is_selected(key, space?)` tests one numeric key or a legacy string key.
Source slot names resolve to their shared key space.
Omit the space to read the latest snapshot.

Caliper App submits a fence after its color passes and CPU writes, then waits before it copies the mask.
A script after `scene.finish()` can read the new selection in that frame.
Caliper Web returns the last completed copy while the next copy remains in flight.
A version describes the returned count and bits, and never describes an incomplete copy.
Keep the previous result until the version changes.

Gesture replay waits for the final snapshot with a ten-second hang guard.
The checks impose no frame-count or frame-time limit.
Native Metal published the snapshot in the gesture frame.
The final snapshot delay reached three frames on hardware WebGPU for one million rows.
SwiftShader reached four frames with 10,000 rows.

CPU highlights and the selection version converged within four frames on hardware WebGPU and six frames in the full SwiftShader suite.
The replay checks both GPU views against independent expected highlights on every gesture frame, including empty selections.
These delays describe one replay measurement. They are not performance limits.

The native gallery selected 715,300 of 1,000,000 points, exactly equal to the CPU reference count.
Its last lasso dispatch took 0.962417 ms.
The blocking readback took 8,475.62 microseconds for a 125,016-byte snapshot and includes the wait for prior color passes.
The machine used an Apple M5 Max, with 80 percent free memory and load averages of 3.64, 4.13, and 4.28.
These values are one replay measurement, not performance limits.
The gallery includes CPU canvas and plot marks, and checks all four views in the gesture frame.

<!-- fragment: Use the `draw` callback of a UI piece with the `picks` and `ui` globals and a `manifold` pick space. -->
```luau
local count, version = picks.count("manifold")
local mask, mask_version = picks.mask("manifold")
assert(mask == nil or version == mask_version)
ui.text(string.format("%d selected", count))
```

### Theme Tokens, Data Access, Picks, and Commands

Five additional modules expose Sternbild design tokens, blueprint data, the step cursor, linked picks, and typed commands. Every color token in `theme` is a read-only packed `RGBA8` integer from `sternbild_tokens.h` and `src/runtime/ui/sternbild_theme_colors.inc`. `theme.colormap(name, t)` evaluates all 16 built-in colormaps from `tools/colors/shared_colors.json` through `src/gpu/colormaps/colormap_tables.h`. `theme.rgba(r, g, b, a?)` packs byte channel values from `0` to `255` into an `RGBA8` integer, and `theme.with_alpha(color, alpha)` replaces the alpha byte.

State and source tables connect a UI piece to the open blueprint session without raw pointers. `state.get(id)` and `state.set(id, value)` read and update session `ValueStore` (`src/core/session/values.h`). `params.get(name)` reads resolved `[[program]]` parameters and reference bindings. `sources.series(slot)`, `sources.tensor(slot)`, `sources.table(slot)`, and `sources.resource(name)` expose read-only snapshots at the active time cursor step. Through `sources.resource(name)`, a script also reads published `[[resources]]` from a companion `derive.wgsl` half.

Frame metadata, cursor state, and linked selections arrive through `ctx`, `cursor`, and `picks`. The `ctx` table supplies `ctx.width`, `ctx.height`, `ctx.dt`, `ctx.frame`, `ctx.step`, `ctx.viewer_only`, `ctx.can_evaluate`, and `ctx.app_evaluates`. `cursor.get()` returns a read-only `CursorInfo` table with the active step, kept step bounds, live flag, playback state, and kept `steps` array. `cursor.set(target)` jumps to a step number or applies a `CursorSetOpts` table, `cursor.step(delta)` steps through kept history, and `cursor.follow()` resumes live mode. `picks.selection(space_or_panel?)` and `picks.hovered(space_or_panel?)` read versioned picks across key spaces, while `picks.select(target?)`, `picks.hover(target?)`, and `picks.version(space?)` update or query pick state.

Interactive writes use two paths: `state.set`, `picks.select`, and `cursor.*` update values directly, and `cmd.run(name, args?)` queues typed commands. Each `cmd.run` call appends a typed request to a per-frame buffer and never invokes session code inside Dear ImGui. After the draw, the app submits the requests to `CommandQueue` with origin `agent` and client `piece`. The session checks each command against its schema and [approval rules](../agents/run-control-and-events.md#approval-rules). The command determines whether the session records it in the journal or the undo history. Offscreen `panel.render` frames suppress outbound commands completely. In a viewer page of Caliper Web, `ctx.viewer_only` is `true`, `cmd.run` sends no HTTP write requests, and `state.set`, `picks.select`, and `cursor.*` stay local to the page. In the browser page of the person, `ctx.viewer_only` is also `true`, and `cmd.run` has an effect only for the pen input of **Digit Canvas** (`stroke.edit`). The page sends this input to the app window as `stroke.input`.

In Caliper App and in the browser page of the person, `state.set` sends a `state.set` command to the session. Several windows can show the same instrument, and each window runs its own copy of the piece. The last command that the session completes sets the value for all windows. Four rules follow for the author of a piece:

- **Results.** Write a state that holds a result of the piece only when `ctx.can_evaluate` is `true`. A window that cannot evaluate has no result, and its write would replace the result of the window that evaluates. When several panels show one result, store the result and its run in one state, for example a list of texts. A window that cannot evaluate then shows the stored result, and not the newest reply, which can belong to a scan that did not end. The two panels of Decision Boundary do this with the state `flip_scan`, the landscape of Spatial Robustness with `sr_land`, its shift measures with `sr_scan`, and the map of Digit Occlusion with `shown_map`. Give the next result an identity in its record, then a window reads the record one time for each result.
- **Run of a Result.** A result belongs to a run. Keep the value of `ctx.run` in a state beside the result, and write that state after the result in the same frame. Show the result only when the stored run equals `ctx.run`. The window that evaluates clears a stored result when the two differ. Without this rule a window that opens after the start of a new run shows a result of the old run. The pieces `mnist_transform_probe`, `occlusion_probe_scores`, `spatial_robustness`, `mnist_probe_scores`, `robustness_chart`, `morph_boundary_stage` and `morph_digit_selector` do this.
- **Inputs.** Write an input of the person, for example a press or a drag, in the window where the person acts. That window can also be one that cannot evaluate. Keep each input in a state, also a counter such as the one of a Rescan button, because the piece of the app window sees only the states.
- **Unchanged Values.** A piece can call `state.set` in each frame. Caliper sends a command only for the last value of a frame, and only when it differs from the value that the window has. If the session refuses a value, Caliper does not send it again while the piece asks for the same value.

`state.get(id)` returns the value that the window asked for until a frame includes its command. Thus a slider does not move back while the command waits.

<!-- BEGIN checked ui_luau members theme..cmd -->
| Module | Members and Signatures | Scope and Access |
|---|---|---|
| `ctx` | `ctx.width, ctx.height, ctx.dt, ctx.frame, ctx.step, ctx.viewer_only, ctx.can_evaluate, ctx.app_evaluates, ctx.run_state, ctx.run, ctx.props` | Read-only per-frame panel dimensions, timing, cursor step, viewer flag, evaluation flag, whether the app window evaluates for this page, name of the shown run, properties, and run state (`none` means attached before the first step, nil means no run is attached) |
| `theme` | `ground, deep, plate, plate_hover, rule, rule_faint, text, secondary, faint, accent, focus, line, flat_point, warning, status_error, error_text, status_run, status_wait, ui_size, small_size, mono_size, text_scale, row_height, pad, gap, space_1, space_2, space_3, rule_width, theme.series_color(index) -> number, theme.colormap(name, t) -> number, theme.rgba(r, g, b, a?) -> number, theme.with_alpha(color, alpha) -> number` | Read-only packed Sternbild color tokens, scaled font metrics, and layout spacing. Helpers supply series colors, evaluate 16 built-in colormaps, pack RGBA channels, and update alpha. |
| `state` | `state.get(id) -> any, state.set(id, value)` | Session `ValueStore` in Caliper App and in the browser page of the person, page-local values in a viewer page |
| `params` | `params.get(name) -> number?` | Read-only resolved program parameters and blueprint references |
| `sources` | `sources.series(slot) -> SeriesData?, sources.series_bounds(slot, x_log?, y_log?) -> { count: number, x_min: number?, x_max: number?, y_min: number?, y_max: number? }?, sources.series_nearest(slot, x) -> (number?, number?), sources.tensor(slot) -> TensorData?, sources.tensor_step(slot) -> number?, sources.tensor_generation?(slot) -> number?, sources.evaluation_id(slot) -> (string?, string?), sources.table(slot) -> TableData?, sources.resource(name) -> ResourceData?` | Read-only data snapshots and published piece resources at `ctx.step`. A `?` after a function name marks an optional function. |
| `picks` | `picks.count(space?) -> (number, number), picks.mask(space?) -> (buffer?, number), picks.is_selected(key, space?) -> boolean, picks.selection(space_or_panel?) -> PickData?, picks.hovered(space_or_panel?) -> PickData?, picks.select(target?), picks.hover(target?), picks.version(space?) -> number` | Versioned linked hover and selection state across key spaces |
| `cursor` | `cursor.get() -> CursorInfo, cursor.set(target), cursor.step(delta), cursor.follow()` | Read-only `CursorInfo` snapshot and continuous step scrub in Caliper App and Caliper Web |
| `anim` | `anim.value(id, target, opts?) -> number, anim.vec2(id, tx, ty, opts?) -> (number, number), anim.settled(id?) -> boolean` | Deterministic host-owned eased channels per VM |
| `cmd` | `cmd.run(name, args?, parent_evaluation?) -> string?` | Queues typed command-table calls into `CommandQueue` after draw completes |
<!-- END checked ui_luau members theme..cmd -->

### Tensor Reads

The [resource limits](#resource-limits) table gives the maximum number of tensor values per panel and frame. The source is `piece_ui_tensor_values_max` in `registry/limits.toml`. Each call to `sources.tensor` counts again, even for the same slot. If the total exceeds the maximum, Caliper rejects the frame with `program.ui_over_limits`. A Luau `pcall` cannot catch the frame error.

For one read per frame, check for a prepared copy with `sources.tensor_generation(slot)`. Any number, including zero, identifies a prepared copy. For an ordinary tensor in Caliper App, `nil` means that data is absent or that the tensor exceeds the maximum. Both can lack a step, thus `sources.tensor_step(slot)` cannot always tell them apart. Use one message for both.

Only a successful read supplies `shape` and `truncated`. Caliper Web and the oversized fixture of `blueprint.check` can supply a truncated copy that fits the maximum. Check `truncated` before you use the values. Reuse the result for the rest of the frame.

An embedded host can omit `sources.tensor_generation` or supply only raw data. The paired evaluation results for stroke evidence in Caliper App also use raw data. This example skips such data because it cannot test the size before the read.

```luau
--8<-- "src/runtime/interface_engine/tests/test_ui_sources_library.cpp:read-scores"
```

### Motion and Easing

The `anim` module gives UI pieces deterministic, host-owned motion in Caliper App and Caliper Web (`src/runtime/interface_engine/ui_anim.h`). Each `UiVm` keeps an internal channel table outside the Luau heap. The table holds at most `262,144` live channels (`piece_ui_anim_channels_max` in `registry/limits.toml`) and evicts least-recently-used entries when full.

`anim.value(id, target, opts?)` tracks one numeric channel across frames. On the first call for `id`, it sets the initial value to `opts.from` if present, or to `target` if not. When `target` moves past `opts.epsilon` (default `1e-4`), the channel starts a new curve from its current value. Each frame adds `ctx.dt` once per channel and clamps non-finite `target`, `duration`, and `dt` values safely without `NaN` propagation. A `duration` of `0` snaps directly to `target`, and the default `duration` is `0.22` seconds.

Three curves in `AnimCurve` match `easing@1` (`src/compute/programs/library/lib/easing/1.wgsl`):

- **Out cubic** (`"out_cubic"`, default): Evaluates `1 - (1 - x)^3` for fast initial motion with a smooth arrival.
- **Smooth** (`"smooth"`): Evaluates `x * x * (3 - 2 * x)` for symmetric ease-in and ease-out motion.
- **Linear** (`"linear"`): Evaluates `x` for constant-rate motion over `duration`.

`anim.vec2(id, tx, ty, opts?)` drives two synchronized channels, `id .. ":x"` and `id .. ":y"`, and returns `(x, y)`. `anim.settled(id?)` returns `true` when channel `id` reaches its target, or when all channels from the current or previous frame reach their targets. After `draw(ctx)` finishes, `UiFrameResult` and `UiPanelDrawOutput` expose `anim_settled` to C++ hosts and `blueprint.check`.

In `blueprint.check`, `"op": "settle"` advances at least one frame at fixed `dt` (default `1/60` s) until every UI panel reports `anim_settled == true`. The step runs up to `frames` iterations (default `60`, maximum `240`, `blueprint_check_gesture_settle_frames_max` in `registry/limits.toml`). Each channel advances only from fixed `dt`, thus two runs with identical scripts render identical frames. Each `replay` entry also records `anim_settled`.

<!-- BEGIN checked ui_luau functions anim -->
| Function | Signature | Behavior |
|---|---|---|
| `anim.value` | `anim.value(id, target, opts?) -> number` | Eases one channel toward `target` with `AnimOpts` |
| `anim.vec2` | `anim.vec2(id, tx, ty, opts?) -> (number, number)` | Eases synchronized `id .. ":x"` and `id .. ":y"` channels |
| `anim.settled` | `anim.settled(id?) -> boolean` | Reports `true` when `id` or all recent active channels reach their targets |
<!-- END checked ui_luau functions anim -->

### Host-Loaded Furniture Modules

Six read-only Luau furniture modules (`axis`, `colorbar`, `legend`, `class_bars`, `tensor_view`, and `state_typed`) load into every UI piece VM. Each module is a file in `src/runtime/interface_engine/host_modules/`, and the build embeds its text. In `src/runtime/interface_engine/ui_host_modules.cpp`, the runtime compiles their `--!strict` bytecode once through `std::call_once` and installs them on the main VM state after C host globals register. A recursive `deep_freeze_table` pass marks every reachable module table and metatable read-only before `luaL_sandbox(L)` seals the shared environment. Scripts thus read module functions and defaults directly with zero `require` calls and zero mutable shared state across frames.

Every furniture module uses only Sternbild `theme` tokens and checks all numeric inputs for finiteness before draw calls run. Each visual module renders a defined, overlap-free state for empty, NaN, constant (`min == max`), and oversized or truncated data. In `src/runtime/interface_engine/ui_defs.d.luau`, `read`-qualified option and item record types let strict scripts pass table literals and arrays without mutable casts. Both native builds and `caliper-views.wasm` compile the same `ui_host_modules.cpp` translation unit and embed the same Luau files.

<!-- BEGIN checked ui_luau furniture -->
| Module | Function Signatures | Defined Bad-Data States |
|---|---|---|
| `axis` | `axis.ticks(lo, hi, max_ticks?) -> { number }, axis.format_tick(v) -> string, axis.draw_x(x, y, w, lo, hi, opts?), axis.draw_y(x, y, h, lo, hi, opts?)` | Empty `"No range"`, NaN amber badge, constant midpoint tick, `"Trunc"` badge and compact scientific ticks |
| `colorbar` | `colorbar.draw(x, y, w, h, cmap, lo, hi, opts?)` | Empty hatched strip with `"No data"`, NaN hatched strip and `"NaN"` badge, constant midpoint fill and tick, `"Truncated"` badge |
| `legend` | `legend.draw(x, y, w, items?, opts?) -> string?` | Empty `"No series"` pill, NaN color fallback to `theme.series_color(i)`, single-item swatch, oversized `"+N more"` pill |
| `class_bars` | `class_bars.draw(x, y, w, h, probs_or_logits?, opts?) -> number?` | Empty `"Waiting for scores"`, NaN badge with amber-bordered slots, constant `"Uniform"` badge, oversized `"Top K of N"` badge |
| `tensor_view` | `tensor_view.draw(id, x, y, w, h, tensor_or_values?, opts?) -> TensorViewState` | Empty hatched `"Empty tensor"` frame, diagonal-slashed NaN cell masks and `"NaN"` badge, constant `"Constant <v>"` caption, downsampled `"Truncated"` badge |
| `state_typed` | `state_typed.number(id, fallback, min?, max?) -> number, state_typed.int(id, fallback, min?, max?) -> number, state_typed.bool(id, fallback) -> boolean, state_typed.str(id, fallback, max_len?) -> string, state_typed.numbers(id, fallback, max_len?) -> { number }` | Rejects absent, wrong-type, or non-finite values, clamps numeric bounds, rounds integers, truncates strings, and filters non-finite array entries |
<!-- END checked ui_luau furniture -->

`class_bars.draw` uses horizontal rows by default. Set `orientation = "vertical"` for a compact chart with class labels below the bars. Hover a bar for its probability.

[](){#same-frame-continuous-channel}

### Continuous Channel

Interactive controls inside `ui.luau` drive GPU views and step history through a direct continuous channel. Caliper App previews state writes before GPU scene panels draw. A panel with stamped UI sources keeps its scene at the input step until that complete frame commits the cursor write. The next frame selects the new step for labels, images, and scene resources together. Panels without stamped UI sources can preview cursor writes before the scene draw. These direct writes create zero review cards, zero `CommandJournal` entries, and zero `CommandHistory` undo steps.

A viewer page of Caliper Web applies continuous updates inside the page with no HTTP write requests. Each `panel.data` response for a `ui` or `scene` panel carries `cursor_info` with the kept step range.

When a UI piece completes a frame, the page applies its `state.set` and `cursor.*` writes. Companion UI pieces can read the results on their next eligible draw. `ProgramViews` uses the accepted parameters and cursor on its next draw. `WebPrograms` retains resource versions in step order up to each piece's `keep` limit, with a maximum of 4,096 steps.

### Option and Record Types

The embedded `.d.luau` declarations define exact field names and types for every option table, data snapshot, and pointer input record (`src/runtime/interface_engine/ui_defs.d.luau`). Before a panel draws its first frame, `piece.check` rejects a field with the wrong type. In `CanvasInput`, `ImageInput`, and `SceneInput`, `down`, `clicked`, `double_clicked`, and `released` are `boolean` values for the left mouse button. The `buttons_down`, `buttons_clicked`, `buttons_double_clicked`, and `buttons_released` fields contain read-only `MouseButtons` tables for the `left`, `right`, and `middle` buttons.

A call takes its option table or a `TensorData` table in the call, from a variable with the declared type, or from a variable with no declared type. Declare the type of the variable if the script sets a field with fixed text values after it makes the table. Declare `{ GestureMark }` or `{ TableHeaderSwatch }` for a variable that holds a list of these records.

`piece.check`, `piece.update` and `piece.save` refuse an unknown key, a value without a key or text in place of an option table. They report `piece.ui_lint_invalid_options` at the line and column of the error.

An overload of `plot.line`, `plot.bars` or `plot.shaded` can accept a style table as an empty list. For `plot.scatter` with a source, one option type can omit a field that the other type declares. If Luau accepts such a call, the check compares each value with the types that the field accepts. A wrong type gives the same code at the value.

A saved piece with one of these errors still loads. The commands `blueprint.validate` and `blueprint.check` return the code as a warning.

The rule reads a table in the call, a table with a declared type, and a local table that has no declared type. It also reads the fields that the script sets later in this local table. A source name remains valid where the call accepts a string.

The rule does not read a table of type `any`, or a table with no declared type that comes from a function, a loop or a field. For these tables, some calls refuse an unknown key when they draw, and the other calls ignore it.

`CanvasInput` also provides `pressed`, `dragging`, `buttons_pressed`, `origin_x`, `origin_y`, and `hit`, and `ImageInput` omits those six fields. On the left mouse button, `pressed` is `true` on the button-down frame, while `clicked` is `true` only on release without drag. `origin_x` and `origin_y` record the press position inside the canvas box, and `dragging` is `true` during an active left-button drag. `hit` holds the topmost hit ID from the previous frame of that canvas, or `nil` when no shape matched.

<!-- BEGIN generated ui_luau types -->
| Type Name | Fields |
|---|---|
| `UiContext` | `{ width: number, height: number, dt: number, frame: number, step: number?, viewer_only: boolean, can_evaluate: boolean, app_evaluates: boolean, run_state: string?, run: string?, props: { [string]: any }? }` |
| `SeriesData` | `{ x: { number }, y: { number } }` |
| `TensorData` | `{ shape: { number }, dtype: string, values: { number }, truncated: boolean?, generation: number?, steps: { number }? }` |
| `TableData` | `{ columns: { string }, rows: { { any } }, total_rows: number, truncated: boolean? }` |
| `ResourceData` | `{ step: number, count: number, stride: number, width: number, height: number, fields: { string }, values: { any }, truncated: boolean? }` |
| `PickKey` | `number | string` |
| `PickKeyList` | `{ number } | { string } | { PickKey }` |
| `ColumnRef` | `string | number` |
| `PickData` | `{ key: PickKey?, keys: { PickKey }?, panel: string?, version: number, entity: string?, space: string?, index: number?, row_id: number?, row: number?, column: number?, x: number?, y: number?, z: number?, value: number?, step: number?, annotation: string?, program: string?, item: number?, fields: { [string]: number }? }` |
| `PickTarget` | `number | string | { read clear: boolean?, read key: PickKey?, read keys: PickKeyList?, read entity: string?, read space: string?, read index: number?, read row_id: number?, read row: number?, read column: number?, read x: number?, read y: number?, read z: number?, read value: number?, read step: number?, read annotation: string?, read fields: { [string]: number }? }` |
| `SliderOpts` | `{ logarithmic: boolean?, format: string? }` |
| `InputTextOpts` | `{ hint: string?, max_length: number?, enter_only: boolean? }` |
| `TableOpts` | `{ borders: boolean?, row_bg: boolean?, resizable: boolean?, scroll_y: boolean?, fixed_fit: boolean?, booktabs: boolean?, width: number?, height: number?, row_height: number? }` |
| `TableHeaderSwatch` | `{ col: number, color: number, right: boolean? }` |
| `TableSourceRowsOpts` | `{ numeric: { boolean }?, row_height: number? }` |
| `AreaOpts` | `{ order: number?, bg: number?, border: boolean?, padding: number?, scroll: boolean?, interactive: boolean? }` |
| `PlotOpts` | `{ width: number?, height: number?, x_label: string?, y_label: string?, x_min: number?, x_max: number?, y_min: number?, y_max: number?, x_log: boolean?, y_log: boolean?, legend: boolean?, panel_style: boolean?, no_inputs: boolean?, auto_fit_x: boolean?, auto_fit_y: boolean?, log_ticks_x: boolean?, log_ticks_y: boolean?, log_x_min: number?, log_x_max: number?, log_y_min: number?, log_y_max: number? }` |
| `PlotScatterSourceOpts` | `{ x: ColumnRef?, y: ColumnRef?, color_col: ColumnRef?, size_col: ColumnRef?, color: number?, size: number? }` |
| `MarkKey` | `number | string` |
| `PlotScatter3DOpts` | `PlotScatterSourceOpts & { z: ColumnRef?, width: number?, height: number?, x_label: string?, y_label: string?, z_label: string?, fit: boolean? }` |
| `PlotSpec` | `{ read color: number?, read line_weight: number?, read fill_color: number?, read fill_alpha: number?, read marker: string?, read marker_size: number?, read bar_size: number?, read horizontal: boolean?, read key: PickKey?, read keys: PickKeyList?, read key_space: string?, read source: string?, read x: ColumnRef?, read y: ColumnRef?, read auto_highlight: boolean?, read selectable: boolean? }` |
| `CanvasRect` | `{ x: number, y: number, w: number, h: number }` |
| `MouseButtons` | `{ left: boolean, right: boolean, middle: boolean }` |
| `ModKeys` | `{ ctrl: boolean, shift: boolean, alt: boolean, super: boolean }` |
| `CoordSpace` | `"pixels" | "plot" | "world"` |
| `FillOpts` | `{ read rule: string?, read id: string?, read hit_padding: number?, read space: CoordSpace?, read z: number?, read screen_space: boolean?, read key: PickKey?, read key_space: string?, read auto_highlight: boolean?, read selectable: boolean? }` |
| `StrokeOpts` | `{ read join: string?, read cap: string?, read miter_limit: number?, read screen_space: boolean?, read id: string?, read hit_padding: number?, read space: CoordSpace?, read z: number?, read key: PickKey?, read key_space: string?, read auto_highlight: boolean?, read selectable: boolean? }` |
| `CanvasTextOpts` | `{ read mono: boolean?, read size: number?, read align_x: number?, read align_y: number?, read id: string?, read space: CoordSpace?, read z: number?, read key: PickKey?, read key_space: string?, read auto_highlight: boolean?, read selectable: boolean? }` |
| `CanvasMarkOpts` | `{ read key: PickKey?, read key_space: string?, read id: string?, read hit_padding: number?, read space: CoordSpace?, read z: number?, read auto_highlight: boolean?, read selectable: boolean? }` |
| `DragOpts` | `{ button: ("left" | "right")?, space: CoordSpace?, z: number?, axis: ("x" | "y")?, path: { { number } }?, min_x: number?, max_x: number?, min_y: number?, max_y: number?, snap_x: number?, snap_y: number?, snap_values: { number }?, radius: number? }` |
| `DragState` | `{ active: boolean, started: boolean, changed: boolean, released: boolean, cancelled: boolean, hovered: boolean, dx: number, dy: number, t: number? }` |
| `GestureMark` | `{ key: MarkKey, x: number, y: number, z: number?, key_space: string? }` |
| `BrushOpts` | `{ space: CoordSpace?, z: number?, key_space: string?, draw: boolean?, clear_on_click: boolean?, marks: { GestureMark }? }` |
| `LassoOpts` | `{ space: CoordSpace?, z: number?, key_space: string?, draw: boolean?, clear_on_click: boolean?, marks: { GestureMark }? }` |
| `RegionBounds` | `{ x0: number, y0: number, x1: number, y1: number }` |
| `RegionGestureState` | `{ active: boolean, started: boolean, changed: boolean, released: boolean, cancelled: boolean, cleared: boolean, has_selection: boolean, x0: number, y0: number, x1: number, y1: number, plot_bounds: RegionBounds?, points: { { number } }? }` |
| `CanvasLocalPointer` | `{ hovered: boolean, active: boolean, x: number, y: number, dx: number, dy: number, origin_x: number, origin_y: number, drag_x: number, drag_y: number, down: boolean, pressed: boolean, dragging: boolean, released: boolean, clicked: boolean, double_clicked: boolean }` |
| `CanvasInput` | `{ hovered: boolean, active: boolean, x: number, y: number, dx: number, dy: number, origin_x: number, origin_y: number, drag_x: number, drag_y: number, wheel: number, wheel_x: number, down: boolean, pressed: boolean, dragging: boolean, clicked: boolean, double_clicked: boolean, released: boolean, buttons_down: MouseButtons, buttons_pressed: MouseButtons, buttons_clicked: MouseButtons, buttons_double_clicked: MouseButtons, buttons_released: MouseButtons, mods: ModKeys, hit: string? }` |
| `ImageInput` | `{ hovered: boolean, active: boolean, x: number, y: number, dx: number, dy: number, drag_x: number, drag_y: number, wheel: number, wheel_x: number, down: boolean, clicked: boolean, double_clicked: boolean, released: boolean, buttons_down: MouseButtons, buttons_clicked: MouseButtons, buttons_double_clicked: MouseButtons, buttons_released: MouseButtons, mods: ModKeys, tex_x: number?, tex_y: number?, index: number?, space: string?, pick: PickData?, hover_pick: PickData? }` |
| `ImageOpts` | `{ read width: number?, read height: number?, read colormap: string?, read min: number?, read max: number?, read border: boolean?, read selectable: boolean?, read space: CoordSpace?, read z: number?, read key: PickKey?, read key_space: string?, read auto_highlight: boolean? }` |
| `HeatmapOpts` | `{ read colormap: string?, read scale_min: number?, read scale_max: number?, read min: number?, read max: number?, read label_format: string?, read x_min: number?, read x_max: number?, read y_min: number?, read y_max: number?, read col_major: boolean?, read selectable: boolean?, read key_space: string?, read auto_highlight: boolean? }` |
| `PlotDragOpts` | `{ color: number?, thickness: number?, size: number?, no_fit: boolean?, no_inputs: boolean?, delayed: boolean? }` |
| `PlotLimits` | `{ x_min: number, x_max: number, y_min: number, y_max: number }` |
| `CursorInfo` | `{ step: number, first: number, latest: number, live: boolean, playing: boolean, speed: number, has_history: boolean, steps: { number } }` |
| `CursorSetOpts` | `{ step: number?, live: boolean?, playing: boolean?, speed: number? }` |
| `AnimCurve` | `"smooth" | "out_cubic" | "linear"` |
| `AnimOpts` | `{ duration: number?, curve: AnimCurve?, from: number?, epsilon: number? }` |
| `SceneOpts` | `{ key_space: string?, camera: ("pan_zoom" | "orbit")?, interactive: boolean?, y_down: boolean?, center_x: number?, center_y: number?, half_height: number?, lock_view: boolean?, target: { number }?, distance: number?, azimuth: number?, elevation: number?, up: ("y" | "z")?, axes: boolean?, labels: boolean?, scale_bar: boolean?, program: string?, panel: string?, live_scene: string?, delegate: boolean? }` |
| `ScenePointsOpts` | `{ read xs: { number }?, read ys: { number }?, read zs: { number }?, read colors: { number }?, read color: number?, read radii: { number }?, read size: number?, read source: string?, read x: ColumnRef?, read y: ColumnRef?, read z: ColumnRef?, read color_col: ColumnRef?, read size_col: ColumnRef?, read colormap: string?, read vmin: number?, read vmax: number?, read key: PickKey?, read keys: PickKeyList?, read key_space: string?, read auto_highlight: boolean?, read selectable: boolean? }` |
| `SceneLinesOpts` | `{ read xs: { number }?, read ys: { number }?, read zs: { number }?, read colors: { number }?, read color: number?, read width: number?, read strip: boolean?, read source: string?, read x: ColumnRef?, read y: ColumnRef?, read z: ColumnRef?, read color_col: ColumnRef?, read colormap: string?, read vmin: number?, read vmax: number?, read key: PickKey?, read keys: PickKeyList?, read key_space: string?, read auto_highlight: boolean?, read selectable: boolean? }` |
| `SceneInput` | `{ hovered: boolean, active: boolean, x: number, y: number, dx: number, dy: number, drag_x: number, drag_y: number, wheel: number, wheel_x: number, down: boolean, clicked: boolean, double_clicked: boolean, released: boolean, buttons_down: MouseButtons, buttons_clicked: MouseButtons, buttons_double_clicked: MouseButtons, buttons_released: MouseButtons, mods: ModKeys, pick: PickData?, hover_pick: PickData? }` |
| `AxisOpts` | `{ read max_ticks: number?, read label: string?, read tick_len: number?, read color: number?, read text_color: number?, read show_line: boolean?, read empty: boolean?, read truncated: boolean?, read side: string?, read max_label_width: number? }` |
| `ColorbarOpts` | `{ read orientation: string?, read steps: number?, read max_ticks: number?, read label: string?, read empty: boolean?, read has_nan: boolean?, read truncated: boolean?, read show_labels: boolean? }` |
| `LegendItem` | `{ read key: string?, read label: string, read color: number?, read value: string?, read active: boolean?, read muted: boolean? }` |
| `LegendOpts` | `{ read orientation: string?, read max_items: number?, read max_height: number?, read active_key: string?, read empty_text: string?, read swatch_size: number?, read on_click_only: boolean? }` |
| `ClassBarsOpts` | `{ read orientation: ("horizontal" | "vertical")?, read labels: { read [number]: string }?, read true_class: number?, read pred_class: number?, read index_base: number?, read retained: boolean?, read max_bars: number?, read min_bar_width: number?, read is_logits: boolean?, read title: string?, read empty_text: string?, read truncated: boolean?, read show_values: boolean? }` |
| `TensorViewOpts` | `{ read width: number?, read height: number?, read colormap: string?, read min: number?, read max: number?, read colorbar: boolean?, read show_caption: boolean?, read title: string?, read border: boolean?, read truncated: boolean?, read max_cells: number? }` |
| `TensorViewState` | `{ read hovered: boolean, read clicked: boolean, read row: number?, read col: number?, read value: number?, read is_nan_cell: boolean, read min: number?, read max: number?, read width: number, read height: number, read nan_count: number, read empty: boolean, read constant: boolean, read truncated: boolean }` |
<!-- END generated ui_luau types -->

In `FillOpts`, `rule` accepts `"nonzero"` (default) or `"evenodd"`. `id` sets an optional hit ID, and `hit_padding` adds a non-negative screen-pixel expansion for hit tests (default `0.0`). `screen_space` keeps circle and ellipse radii in surface pixels when `true` in `"plot"` or `"world"` space. `space` overrides the active `CoordSpace`, and `z` sets the default `"world"` depth (default `0.0`).

In `StrokeOpts`, `join` accepts `"miter"` (default), `"round"`, or `"bevel"`, and `cap` accepts `"butt"` (default), `"round"`, or `"square"`. `miter_limit` takes a positive ratio (default `4.0`), and `screen_space` keeps stroke thickness and circle or ellipse radii in pixels when `true`. The `space`, `z`, `id`, and `hit_padding` fields match `FillOpts`.

In `CanvasTextOpts`, `mono` selects the monospace font when `true` (default `false`). `size` sets the local pixel size, and `0` or omitted uses `theme.ui_size` or `theme.mono_size`. `align_x` and `align_y` set anchor fractions where `0.0` is left or top (default), `0.5` is center, and `1.0` is right or bottom. `id` sets an optional hit ID, and `space` and `z` map the text anchor in `"pixels"`, `"plot"`, or `"world"` space. In `ImageOpts`, `space` and `z` apply to `canvas.image`, while `ui.image` accepts only `"pixels"`.

### Live Model Evaluation

A UI piece evaluates interactive inputs on the watched model through `cmd.run("run.eval", args)`. The key `values` takes a flat table of numbers, a `{ source = "<slot>" }` reference or a Luau buffer of little-endian `float32` values. [Run Control and Managed Run Commands](../reference/mcp-commands.md#run-control-and-managed-run-commands) lists the other arguments, and [Tools](../agents/mcp-server.md#tools) says where to read their limits. A call with only `request_id` polls a retained reply without another forward pass.

Luau `buffer` values pass as binary sidecar payloads, not JSON number arrays, thus a `3x512x512` (`3 MiB`) input transfers cleanly. Payloads up to `16,384` elements use `data_b64` base64 chunks, and larger payloads use a Caliper Net v3.2 binary `Section` named `"input"`. The journal of the app has no entry for `run.eval`, because the command only reads.

`RunControls` keeps at most one `run.eval` request in flight on the wire for each requester. A request without a key is one requester, and each `key` of a scores request is another requester ([Requests by Key](#requests-by-key)). While the request of a requester waits for a reply, newer calls of that requester overwrite its single pending slot. When the reply arrives, the transport dispatches the newest pending input of that requester immediately. Rapid pointer drags thus stay responsive and never trigger `interpret.busy`.

If the connection closes during a scan, Caliper App keeps the last complete result and each unanswered evaluation. When the same session announces `interpretation` on the new connection, the app sends each unanswered request again. The input and tag stay the same. A different session receives none of these requests.

A `run.eval` request that a piece or an agent sends while the connection is closed waits for the same announcement. The app then sends the newest waiting input of each requester. If the session ends before the connection returns, the request ends with an error. A full reply with `expand.occlude` belongs to one connection and ends with it.

A tensor snapshot exposes `generation`, the version of its served source. Zero means that the source has no version. A native instrument binds its own evaluation results through the usual `live:eval.*` names. The app keeps those results with the instrument that sends the request.

A native `cmd.run("run.eval", args)` call returns the ID of the new request. Call `sources.evaluation_id(slot)` to read the ID of a ready tensor. Compare the IDs before you display a result for new input. All tensors in one full reply carry the same ID. A held cursor reads that complete record at its retained step.

A scores request can take the full reply's ID as the third argument to `cmd.run`. The second value from `sources.evaluation_id(slot)` gives that ID on the scores reply. Use it when a panel displays scores beside the input from another reply. An explicit recording source can show legacy data through `run:<id>/eval.*`.

Stroke Evidence sends one instrument-owned request with `reply = "full"` and `expand.occlude` for a single image. The model and the connection must support `eval_full_occlude`. Caliper App supplies the key and evaluation ID. The input, classification, activations, and occlusion table share the evaluation ID and model step. Bind the table as `live:eval.single.occlusion`. The table uses the same columns as a scores reply. [Scores Reply](#scores-reply)

The runtime sends the request again for the same ink when the run has a newer step than the accepted result. It waits for each reply before the next request. The runtime also keeps the ink of each instrument and gives it to the next controller after an attachment, a new run or a change of the instrument.

A classification evaluation also publishes `live:eval.classification` as one tensor. Each row contains the model step, flattened input, and class probabilities, in that order. A step of `-1` means that the step is unknown. The row pairs input and output in one snapshot, even when other panels submit evaluations. For MNIST, its shape is `[B, 795]`: one step, 784 normalized pixels, and ten probabilities.

A grayscale evaluation batch exposes every sample in the tiled `live:eval.input` source. A single sample keeps its two-dimensional image shape.

Each completed evaluation supplies `live:eval.input`, `live:eval.output`, `live:eval.probs`, and `live:eval.<module>.act` to the requester. The instrument's `live:eval.single.*` sources keep its most recent single-sample reply when a batch arrives. The shared views for external callers keep their own most recent single-sample reply. In `LiveCatalog`, 4-D `(B, C, H, W)` feature maps untile into `[C, H, W]` tensors for `sources.tensor(slot)`. `run.eval` carries `effect = "read"` and runs with no review card. [Read-Only Model Evaluation](../agents/run-control-and-events.md#read-only-model-evaluation)

```luau
--8<-- "examples/luau/digit.luau"
```

#### Scores Reply

A panel that needs only the class scores of a batch sends `reply = "scores"`. The run evaluates the batch without extra hooks for module activations and publishes one score source. An external request without a key uses `live:eval.reply`. It does not publish `eval.input`, `eval.output`, `eval.probs`, `eval.classification`, or any `eval.<module>.act` source. Thus a batch of 530 MNIST rows sends 25,440 bytes of scores instead of every module activation of every row.

`live:eval.reply` is a `float32` tensor of shape `[R, 2 + K]`, with one row for each evaluated row. Column 0 holds the tag of the request. Column 1 holds the model step, or `-1` before the first step. The last `K` columns hold the log-probabilities from `log_softmax` of the model output. When the output already holds probabilities, these columns hold their logarithm, and a zero probability becomes the logarithm of `1.17549435e-38`, the smallest normal `float32`. The summary includes `tag`. The `sources` list gives the actual view name, which depends on the requester.

`tag` is an optional integer from `0` to `16,777,215` (`eval_reply_tag_max`), and it is `0` when absent. `float32` holds each of these integers exactly. A newer request replaces an older request of the same requester that still waits, both in `RunControls` and in the run. Each caller then receives the reply of the newer request, and the tag in column 0 names the request that the reply answers. The model step comes from the run, thus a panel does not compute a step.

`expand` builds the batch from one input of shape `[1, C, H, W]` on the model device. Row 0 is always the input. A scores reply holds at most `4,096` rows (`eval_reply_rows_max`), the largest heatmap extent of the wire, so that `eval.reply` keeps every row, and the run refuses a longer request. The batch also holds at most `4,194,304` values (`eval_input_elements_max`). `fill` is in model input space. Thus `0` is the dataset mean of a normalized model, a gray square as in the occlusion of Zeiler and Fergus, and an empty pixel of the normalized MNIST model is `(0 - 0.1307) / 0.3081`.

<!-- BEGIN generated interpretation scores reply -->
| Expansion | Keys | Batch Rows |
|---|---|---|
| `occlude` | `size, stride, fill` | Row 0 is the input, then one row for each square origin, oy outer and ox inner, from 0 to H - size and W - size in steps of stride, on every channel. |
| `affine` | `dx, dy, angles, fill` | Row 0 is the natural input, then one row for each grid point, dx outer, dy middle and angles inner: the image padded by half its size, a bilinear rotation about the center, a separate bilinear translation and a crop to the center, as in the reference code of Engstrom and others. |
<!-- END generated interpretation scores reply -->

For `occlude`, each pixel in the square takes the value of `fill` on every channel.

Row 0 of an `affine` batch is the natural input, and it is not a grid point. Each next row rotates the input about its center by the angle in degrees, then translates it by `dx` and `dy` pixels, with two bilinear resamples. Engstrom and others, "Exploring the Landscape of Spatial Robustness" (ICML 2019), Section 5, give the MNIST grid: translations of at most 3 pixels and rotations of at most 30 degrees, with 5, 5 and 31 equally spaced values (775 grid points), and zero fill. The paper does not give the resampling. Thus the resampling follows the authors' reference code, `MadryLab/adversarial_spatial` at commit `a1c9e36` (`resnet.py`, lines 40 to 49). The image is padded by half its size on each side (14 pixels for MNIST, as the code pads 16 for 32), rotated about its center, translated with a separate bilinear resample, and cropped back to its center. Thus content that the rotation moves out of the frame can come back with the translation. A positive angle turns the image counterclockwise as displayed, and a positive `dx` or `dy` moves it right or down, as in that code. Samples outside the padded image take `fill` in both resamples.

The run serves a request at its next checkpoint, and at once while it is paused or finished. A script that calls `caliper.watch(model, optimizer, pace=seconds)` also serves requests while each checkpoint holds. A reply that is stamped after a held cursor does not stall the panel, because an evaluation answers the present model.

This call occludes the digit with a gray square of the dataset mean (`fill = 0`), as the occlusion of Zeiler and Fergus does:

<!-- fragment: Supply the normalized digit in `normalized` and an integer tag in `request_tag` before this call from `draw`. -->
```luau
cmd.run("run.eval", {
    shape = { 1, 1, 28, 28 },
    values = normalized,
    reply = "scores",
    tag = request_tag,
    expand = { occlude = { size = 6, stride = 1, fill = 0 } },
})
```

#### Requests by Key

For a scores request, `key` is an optional name for its requester. Caliper App supplies a key for the instrument-owned full request with occlusion. A key uses the view name grammar `[A-Za-z0-9_][A-Za-z0-9_.-]*`. A key of at most `52` bytes lets `eval.reply.<key>` fit the `63`-byte view name limit (`wire_name_max`). The command returns `command.invalid_args` for an invalid or empty key. Omit the key to use the shared requester for an external call. An explicit JSON `null` has the same effect as no key.

A key names a requester, not a request. Each panel keeps one fixed key, and the `tag` names each request. Do not put a counter or a tag in the key. The view of each key stays for the run, and a session holds at most `256` views (`wire_max_views`). Thus the run refuses a new key whose view would pass that limit at once with `interpret.refused`, and the message names the limit. When other views take the room while the key waits, the run refuses the key at the checkpoint in the same way, before its forward pass. The views and the waiting requests of the other keys stay as they are. A key whose view name is already another view of the run, such as `eval.reply.act`, the activation of a module named `reply`, also gets `interpret.refused`.

An external scores request with a key publishes `live:eval.reply.<key>`. The score table has the same columns as `live:eval.reply`. Its tag and step belong to this request. The app assigns a separate key to a request from an instrument. For that request, the run packs the table into an evaluation frame. The `sources` list gives the assigned view name.

A newer request replaces only the waiting request of its own key. It leaves the other keys' requests and their order intact. An external scores request without a key shares the requester of an unowned full request. Panels that use different keys can send scores requests independently.

At a checkpoint, the run serves every key that waits, with one evaluation each, in the order in which the keys began to wait. All of these evaluations use the same model state, thus their replies carry the same step, and the panels of one instrument agree on the step. The run publishes the reply views of the checkpoint in one batch after the last forward pass, and it sends the replies after that batch. Serving two keys at one checkpoint costs the two forward passes that two checkpoints cost. At most `256` requests wait in the run (`eval_waiters_max`). At most `64` keys, the requester without a key included, wait in the run or have a request in flight in `RunControls` (`live_interpretations_max`). `RunControls` keeps `64` interpretation requests with their replies, and the other interpretation methods share them. A request past these bounds gets `interpret.busy`.

An external call with key `scan` publishes `live:eval.reply.scan`. For this `cmd.run` call the app derives the key from the instrument and `scan`.

<!-- fragment: Supply the normalized digit in `normalized` and an integer tag in `request_tag` before this call from `draw`. -->
```luau
cmd.run("run.eval", {
    shape = { 1, 1, 28, 28 },
    values = normalized,
    reply = "scores",
    key = "scan",
    tag = request_tag,
    expand = { occlude = { size = 6, stride = 1, fill = 0 } },
})
```

### Example Instruments

The built-in MNIST workspace (`examples/mnist/`) ships five blueprint instruments in `examples/mnist/instruments/` backed by versioned pieces in `examples/mnist/pieces/`:

1. **Class Separation** uses `mnist_class_axes@9` for the GPU scene, class handles, and cursor controls. The scene uses `points@1` and `lines@1`. The `mnist_digit_inspector@5` piece shows each digit, its class scores, the confusion matrix, and the metric curves. [MNIST](../examples/mnist.md#class-separation)
2. **Stroke Evidence** uses `digit_draw_pad@10` for the digit and prediction. It uses `conv_layer_maps@5`, `pool_and_channel_detail@6`, and `dense_layer_response@6` for the activations. The evidence map uses `stroke_evidence@6`. The five pieces share one complete `run.eval` result. A saved workspace keeps its pins and its own copies of the pieces. Thus the instrument also accepts an earlier version of a piece that has the same bindings. `Bindings::from` in `src/runtime/blueprint_runtime/stroke_evidence.cpp` names these versions. The blueprint uses `history = 400` for each evaluation source, including the legacy scores source. [MNIST](../examples/mnist.md#stroke-evidence)
3. **Decision Boundary** (`examples/mnist/instruments/decision_boundary/decision_boundary.blueprint.toml`, [MNIST](../examples/mnist.md#decision-boundary)): Combines two WGSL programs (`probe_digit_bank` and `probe_digit_meta`) with `morph_digit_selector@4` and `morph_boundary_stage@7` to trace class flips across probe digits.
4. **Digit Occlusion** ([MNIST](../examples/mnist.md#digit-occlusion)): Moves an occlusion square over a probe digit and shows the linked class scores through `run.eval`.
5. **Spatial Robustness** ([MNIST](../examples/mnist.md#spatial-robustness)): Moves a translation handle over a probe digit and shows the prediction across nine shifts. It also shows the loss landscape over rotation and shift through `run.eval`.

Additional fixtures under `tests/support/fixtures/` (`tests/support/fixtures/signal_gain_explorer/` and `tests/support/fixtures/mnist_dashboard/`) verify offscreen capture, layout, and runtime checks across Caliper App and Caliper Web. [Instrument Design](../agents/instrument-design.md) explains the design method, reference breakdowns, readability budgets, and UI lint rules for UI pieces.

## Sandbox and Resource Limits

Each UI piece runs in an isolated Luau VM with a restricted set of capabilities. The UI piece runtime limits the Luau heap and the native memory for each frame. Dear ImGui stack recovery contains script faults within the panel. The Luau step guard applies to synchronous tools and controls. Live panels use **Stop** for cancellation. See [Browser Stop and Restart](#browser-stop-and-restart) for the limit at C callbacks.

### Capability Isolation

Each UI piece VM exposes zero filesystem, network, subprocess, environment, or OS access. At VM creation, the runtime opens only the eight pure standard libraries (`base`, `math`, `string`, `table`, `utf8`, `bit32`, `vector`, and `buffer`). It omits `os`, `debug`, `coroutine`, `io`, `package`, and `require` completely.

Before sandbox seal, the runtime strips `print`, `getfenv`, `setfenv`, `gcinfo`, and `newproxy` from the global table. It installs the read-only Caliper v1 modules (`ui`, `plot`, `canvas`, `scene`, `theme`, `state`, `params`, `sources`, `cursor`, `picks`, `anim`, and `cmd`). It also loads the six host-loaded furniture modules (`axis`, `colorbar`, `legend`, `class_bars`, `tensor_view`, and `state_typed`). Next, it calls `deep_freeze_table` and `luaL_sandbox(L)` to freeze all shared library tables and metatables. Each script runs in an isolated thread environment created with `luaL_sandboxthread(L)`, thus script globals never leak between panels.

### Stack Recovery and Error Card

A Luau error inside a widget or layout callback stops `draw(ctx)` while Dear ImGui or ImPlot scopes stay open. Unclosed windows, child regions, groups, tables, IDs, styles, or plots corrupt later frames or trip Dear ImGui assertions.

Before `draw(ctx)` runs, `UiCheckpoint` records every active Dear ImGui and ImPlot stack depth and draw-list cursor. The runtime also tracks active scopes across `ui.row`, `ui.column`, `ui.group`, `ui.indent`, `ui.scroll`, `ui.area`, `ui.begin_table`, `ui.begin_tab_bar`, `ui.begin_tab_item`, `canvas.begin`, `canvas.reserve`, `plot.begin`, and `scene.begin`. On any runtime error or runaway guard breach, `UiCheckpoint`, `VectorSurface::unwind`, and `ImDrawList` cursor rollback discard partial draw output and restore all scopes.

Runaway guards (`program.ui_over_memory` and `program.ui_over_limits`) use the same recovery sequence. `UiPanelHost` unwinds the failed attempt and displays the last good frame. It runs full Luau garbage collection, then retries `draw(ctx)` once on the next frame. If that retry trips a guard, `UiPanelHost` shows the Sternbild error card. Without a cached frame, `UiPanelHost` collects and retries once in the current frame before it shows an error card.

Source reads, command arrays, and vector operations use cumulative counts for each frame. A breach refuses the frame instead of a partial result. A Luau `pcall` cannot suppress a guard breach.

The error card uses a `plate` fill and a 1 px `status_error` border inside the panel rectangle. Its title uses `error_text` to show the refusal code and 1-based line number, followed by a wrapped plain-text message. Adjacent panels and Caliper App chrome keep normal frame cadence.

### Frame Quality Rule and Slow-Frame Mark

Caliper Web uses the [quality budget](../reference/piece-format.md#validation-and-host-refusal-codes) for the `slowFrame` report. A live panel reads `ui_piece.frame_ms` from the session. The session supplies `kFrameMsDefault` if the piece omits the field. A blueprint page reads `[ui].frame_ms` directly from the piece. A smaller positive value reduces the budget from `kQualityFrameMs`. After a draw, the page reports the effective budget in `frameBudgetMs`.

The browser budget does not change the display deadline or stop a draw. Caliper App uses `kQualityFrameMs` for its report.

A panel that exceeds its budget still draws the frame. The panel shows a Sternbild slow-frame mark in its top-right corner. The mark has a `plate` fill, a 1 px `warning` border, and `warning` monospace text `"Slow N ms"`.

The live app shares one wait budget among all live UI panels in a display frame. The display serves the scene and texture requests of a draw and waits for its end for at most this budget. A draw that ends in that time shows in the frame that started it. After that time the display continues, holds the last complete frame, and serves one request of the draw in each later frame.

In `blueprint.check`, a panel that exceeds the quality budget emits `piece.ui_lint_slow_frame` in `lint`. A slow frame never appears in `runtime_errors`. The foreign piece review card also shows the declared `[ui].frame_ms`.

### Guard Telemetry and Soak Verification

`blueprint.check` collects four post-GC heap samples, 20 frames apart. The first interval supplies warmup. Sustained growth above 2 KiB emits `piece.ui_lint_heap_growth`. This bounded check does not replace the longer soak test.

The checker reports `peak_heap_bytes`, `heap_growth_bytes`, and `guard_usage` for each panel and for the full blueprint. Each entry in `guard_usage` gives `used`, `limit`, and `ratio` for one runtime guard. The keys are `memory_bytes`, `frame_host_bytes`, `source_bytes`, `scene_views`, `tensor_values`, `table_rows`, `resource_elements`, `pick_mask_bytes`, `commands`, `cmd_array_values`, and `cmd_buffer_bytes`. The remaining keys are `anim_channels`, `area_depth`, `source_texture_side`, `source_texture_texels`, and `source_scene_points`.

`heap_growth_bytes` compares live Luau allocations after full collection. `peak_heap_bytes` and the memory guard include reserved allocator pages. Free slots in those pages do not count as live heap growth.

The frame host memory guard counts the native memory of each frame: the draw lists of the panel and its child windows, the textures that the frame uses, staged scene points and lines, widget records with their labels, state values, open vector paths, recorded paths, and the transform stack. `UiVm` checks the total at the start of each host call and at the Luau interrupt before the next call or loop step, thus also between host calls that a C library function such as `table.sort` makes. A call that can pass the budget in one step reserves its real cost before it allocates: the text arguments of every host call (one quad for each byte), plot points and heatmap cells (one quad and two copied coordinates each), plot markers (the vertices and indices of the ImPlot marker), heatmap cell labels (up to 31 glyph quads each), scene points, and image textures. A `ui.text` call reserves what Dear ImGui reserves for it. A wrapped text, which is the default, reserves every byte, because Dear ImGui reserves it from its first visible line to its end. A text without wrapping (`ui.text_mono`, or a text in a row) that is longer than 2,000 bytes reserves only the lines that meet the clip rectangle and two more on each side, because Dear ImGui draws only those lines. When a scatter or a marked line plot alone would pass the budget with its circle markers, each point draws as one filled square with no outline, one quad, as plotting tools switch to a cheaper point for large scatters. The choice depends only on the point count and the style of the plot, and never on what the frame drew before it. Thus the same data always draws the same marks. A scatter point with the default circle needs 1,184 bytes: 16 bytes for the two copied coordinates and 1,168 bytes for the ImPlot circle, which has a fill of 10 vertices and 24 indices and an outline of 40 vertices and 60 indices. Thus, with the frame budget of 128 MiB, a scatter switches to squares above 113,359 points. When a heatmap alone would pass the budget with its cell labels, it draws without them, and this choice also depends only on its own cell count. When a plot fits the budget alone but not together with what the frame drew before it, the frame fails with `program.ui_over_memory`. A final exact count runs after `draw(ctx)` returns. Text inside option tables is not reserved; such a call can pass the budget only by its own size before the next check refuses the frame. The per-VM heap guard also counts resident source textures and shared GPU masks, including mask rollback buffers and snapshots. A rejected source frame restores the previous mask state.

Animation telemetry reports retained channels against the LRU capacity. Area and source-view refusals use guard recovery and report the attempted size. `UiPanelHost` retains the highest use across both attempts in a frame.

The last good frame includes child windows from `ui.area`, scroll regions, and tables. The CPU fallback for source images shares the large-image texture pool. The pool pins textures until a replacement frame succeeds. The frame also holds a lease of the texture of a stock heatmap or image. Thus new panel data does not free a texture that the last good frame draws. GPU source textures use two cache banks to preserve the last good frame during a failed attempt.

Scene views also retain separate color targets for tentative frames. Texture leases keep cached targets alive after viewport eviction. A persistent error clears the saved frame before texture release. The texture retirement owner survives panel closure until the renderer releases uploaded textures.

The soak test (`caliper_ui_soak_tests`, `src/runtime/interface_engine/tests/test_ui_soak.cpp`) draws 2,000 frames after warmup for thirteen MNIST cases. It covers `conv_layer_maps`, `dense_layer_response`, `digit_draw_pad`, `mnist_class_axes`, `mnist_digit_inspector`, `morph_boundary_stage`, `morph_digit_selector`, and `pool_and_channel_detail`. It also covers `digit_occlusion`, `mnist_probe_scores`, `occlusion_probe_scores`, `spatial_robustness`, and `stroke_evidence`. Each case reads the one version in the folder of its piece.

The test checks for drawing errors and error cards. It allows up to 2 KiB of post-GC heap span and up to 2 KiB of growth from warmup or frame 500. It also requires peak heap to stay below `caliper_ui::limits::kMemoryBytesMax`. Acceptance tests in `caliper_ui_tests` and the three Blueprint Runtime GPU shards verify a `256x256` map and a `100,000`-point `scene.points` call with zero refusal. Those three shards are `caliper_blueprint_runtime_gpu`, `caliper_blueprint_runtime_gpu_gallery`, and `caliper_blueprint_runtime_gpu_exemplars`.

### Foreign Piece Review Card

A blueprint from outside the workspace carries `provenance.foreign = true`. Until `provenance.reviewed` holds the piece hash for `program:<id>`, neither Caliper App nor Caliper Web executes its `ui.luau` script.

In Caliper App, `UiPanelHost` draws a Sternbild foreign piece review card inside the panel rectangle. The card shows the piece pin, origin, content hash, active limits, and a source preview of `ui.luau`. When a person clicks `Approve piece`, `Session::approve_foreign_piece` writes the piece target and hash into `provenance.reviewed` as an undoable edit.

No agent, MCP tool, or API caller can approve a foreign piece because `provenance.approve` accepts only the UI origin. Offscreen `panel.render` frames omit the approval button. In Caliper Web, `panel.data` strips `ui.luau` source while the piece stays in review, and the page shows a read-only review notice.

### Resource Limits

The table lists UI guards and their limits. The frame host memory guard limits native allocations for one frame. Live panels use elapsed time for **Held** status and frame quality. In Caliper Web, browser frame timing sets when a slice is due. Elapsed time cannot cancel a live piece. Synchronous execution has a Luau step guard. Values marked "to be derived" come from an earlier calibration.

<!-- BEGIN checked registry ui-guards piece_manifest_max_bytes piece_ui_frame_* piece_ui_source_* piece_ui_memory_* piece_ui_gesture_* piece_ui_plot_* piece_ui_canvas_* piece_ui_commands_* piece_ui_input_* piece_ui_table_* piece_ui_choice_* piece_ui_tensor_* piece_ui_resource_* piece_ui_cmd_* piece_ui_scene_* piece_ui_anim_* piece_ui_area_* piece_ui_vector_* -->
| Setting | Guard | Limit | Enforcement and Basis |
|---|---|---|---|
| `piece_ui_frame_ms_default` | `kFrameMsDefault` | 4 ms | Default budget for one panel when its declaration omits `frame_ms`. |
| `piece_ui_frame_ms_max` | `kFrameMsMax, kQualityFrameMs` | 16 ms | The `blueprint.check` lint `piece.ui_lint_slow_frame` and the runtime use this limit to mark slow frames. Live panels share this budget. It never stops a frame. |
| `piece_manifest_max_bytes` | `kManifestBytes` | 262,144 B (256 KiB) | The loader and `piece.check` refuse a larger `piece.toml` manifest. |
| `piece_ui_source_max` | `kSourceBytesMax, kUiFileBytes` | 262,144 B (256 KiB) | The loader and `piece.check` refuse a larger `ui.luau` source file. The limit bounds the read of an untrusted file. To be derived. |
| `piece_ui_memory_bytes_max` | `kMemoryBytesMax` | 67,108,864 B (64 MiB) | The VM uses a custom `lua_Alloc`. Luau reports `LUA_ERRMEM` at the heap limit. A runaway allocation fails inside the piece and spares the app process and the 2,048 MiB WebAssembly heap. |
| `piece_ui_frame_host_bytes_max` | `kFrameHostBytesMax` | 134,217,728 B (128 MiB) | One frame can allocate this much native memory for draw lists, textures, staged scene data, widget records, state values, paths and transforms. The cap equals that for one resource version. To be derived. |
| `piece_ui_gesture_lasso_vertices_max` | `kGestureLassoVerticesMax` | 32,768 | One lasso keeps this many vertices and drops further points. To be derived. |
| `piece_ui_plot_points_max` | `kPlotPointsMax` | 1,048,576 | Each plot call copies at most this many source rows into native vectors. The same limit applies to the length of a `state.set` array. To be derived. |
| `piece_ui_canvas_primitives_max` | `kCanvasPrimitivesMax` | 200,000 | One gesture scope retains this many marks per frame. The same limit applies to entries in a region `opts.marks` array. To be derived. |
| `piece_ui_commands_per_frame_max` | `kCommandsPerFrameMax` | 256 | The command count per frame equals one quarter of the `CommandQueue` capacity of 1,024. |
| `piece_ui_input_text_bytes_max` | `kInputTextBytesMax` | 4,096 B (4 KiB) | The byte limit applies to `ui.input_text` and to strings in `state.set`. |
| `piece_ui_table_columns_max` | `kTableColumnsMax` | 256 | The column limit applies to `ui.begin_table`. |
| `piece_ui_choice_items_max` | `kChoiceItemsMax` | 1,024 | The item limit applies to `ui.combo`, `ui.segmented` and `ui.tabs`. |
| `piece_ui_tensor_values_max` | `kTensorValuesMax` | 1,048,576 | The guard counts all values that a panel reads in one frame because each copy uses memory outside the Luau heap. To be derived. |
| `piece_ui_table_rows_max` | `kTableRowsMax` | 262,144 | The row count limits native copies of table rows outside the Luau heap. To be derived. |
| `piece_ui_resource_elements_max` | `kResourceElementsMax` | 131,072 | The element count limits native copies of resource elements and cursor steps. To be derived. |
| `piece_ui_cmd_array_values_max` | `kCmdArrayValuesMax` | 262,144 | The count of numbers in flat arrays limits the native JSON expansion of `cmd.run` arguments. To be derived. |
| `piece_ui_cmd_buffer_bytes_max` | `kCmdBufferBytesMax` | 16,777,216 B (16 MiB) | The binary buffer holds the bytes for `eval_input_elements_max` float32 values. Its limit matches the binary `Section` cap. |
| `piece_ui_scene_views_max` | `kSceneViewsMax` | 32 | The viewport count equals `UiSceneHost::kMaxCachedViewports`. |
| `piece_ui_anim_channels_max` | `kAnimChannelsMax` | 262,144 | The animation table keeps channels in native memory across frames. It evicts the least recently used channel first. To be derived. |
| `piece_ui_area_depth_max` | `kAreaDepthMax` | 32 | The area depth equals `kMaxLayoutDepth`. Each level adds a nested `lua_call` below `LUAI_MAXCCALLS`. |
| `piece_ui_source_texture_side_max` | `kSourceTextureSideMax` | 8,192 | On WebGPU, `Backend::create_texture` refuses a source texture with more texels on either side. |
| `piece_ui_source_texture_texels_max` | `kSourceTextureTexelsMax` | 16,777,216 | One RGBA8 texture with this many texels fills the 64 MiB source texture cache. |
| `piece_ui_source_scene_points_max` | `kSourceScenePointsMax` | 4,194,304 | The vertex count per scene batch equals `Scene::kMaxItems` and the Caliper Net batch limit. |
| `piece_ui_vector_batch_triangles_max` | `kVectorBatchTrianglesMax` | 16,384 | The triangle count per batch keeps each chunk below the 16-bit `ImDrawIdx` limit of 65,535. |
<!-- END checked registry ui-guards piece_manifest_max_bytes piece_ui_frame_* piece_ui_source_* piece_ui_memory_* piece_ui_gesture_* piece_ui_plot_* piece_ui_canvas_* piece_ui_commands_* piece_ui_input_* piece_ui_table_* piece_ui_choice_* piece_ui_tensor_* piece_ui_resource_* piece_ui_cmd_* piece_ui_scene_* piece_ui_anim_* piece_ui_area_* piece_ui_vector_* -->

The synchronous tools and controls also use a step limit.

<!-- by hand: synchronous_limit is local to UiFrameGuard::step() in src/runtime/interface_engine/ui_frame_guard.cpp. -->
| Guard | Limit | Enforcement and Basis |
|---|---|---|
| `synchronous_limit` | 16,000,000 | The step guard counts safe points during each module load and draw in synchronous tools and controls. |

On Luau `0.748`, the empty VM heap measured 257,280 B on Mac and 248,336 B in WebAssembly. The sandbox used eight safe libraries and `luaL_sandbox`.

Luau `0.748` sets the C stack limit to 8,000 slots (`LUAI_MAXCSTACK`) and the call depth to 20,000 frames (`LUAI_MAXCALLS`). C calls and patterns have a depth limit of 200 frames (`LUAI_MAXCCALLS`). A string pattern can have up to 32 captures (`LUA_MAXCAPTURES`).

The bytecode limits in `BytecodeBuilder.h` are 255 registers, 200 upvalues and 200 locals. The parser permits 1,000 levels of recursion (`FInt::LuauRecursionLimit`). The type solver permits 1,000 constraints and 500 levels of recursion (`ConstraintSolver.cpp`). The type normalizer has 3,000 units of fuel (`Normalize.cpp`).

Inside the `64 MiB` guard, `UiVm` paces incremental Luau GC and reclaims unreachable tables before large `sources.*` allocations and across frame boundaries. On a guard breach, `UiPanelHost` runs a full GC pass before retry.

## Type-Check Step

The Luau static type checker plays the same load-time validation role for `ui.luau` that Naga (`src/compute/wgsl/`) plays for WGSL. No `ui.luau` file compiles to bytecode or runs in a VM until static analysis succeeds with zero errors. Both `piece.check` and blueprint panel load invoke this same checker so authors and agents receive immediate diagnostics.

The checker runs `Luau::Frontend` with `Luau::SolverMode::New` and `Luau::Mode::Strict` completely in memory. A custom `FileResolver` serves only `"ui.luau"` from `readSource` and returns `std::nullopt` from `resolveModule`, which forbids every `require` import. A custom `ConfigResolver` forces `Luau::Mode::Strict` unconditionally regardless of workspace configuration files.

Two AST pre-checks run before type analysis starts. First, the checker rejects `--!nocheck` and `--!nonstrict` hotcomment overrides so no script weakens strict mode. Second, it walks the parsed AST and rejects user-defined `type function` declarations (`AstStatTypeFunction`). Upstream `DebugLuauTypeFunctionRuntimeHeapLimit` defaults to `0`, and user type functions execute arbitrary code at check time.

Before it freezes `globalTypes`, the checker removes all forbidden globals (`os`, `debug`, `coroutine`, `require`, `print`, `getfenv`, `setfenv`, `gcinfo`, and `newproxy`) from `frontend.globals.globalScope`. It then loads the embedded `.d.luau` declarations for `UiContext`, `AreaOpts`, `CoordSpace`, `MarkKey`, `DragOpts`, `DragState`, `BrushOpts`, `LassoOpts`, `RegionGestureState`, `CursorInfo`, `CursorSetOpts`, `AnimCurve`, `AnimOpts`, `CanvasRect`, `CanvasInput`, `CanvasLocalPointer`, `FillOpts`, `StrokeOpts`, and `CanvasTextOpts`. It also loads `ImageInput`, `SceneOpts`, `ScenePointsOpts`, `SceneLinesOpts`, `SceneInput`, `PlotLimits`, and every v1 module. It also loads strict `read`-qualified declarations for `axis`, `colorbar`, `legend`, `class_bars`, `tensor_view`, and `state_typed`. Every diagnostic maps into a `Verdict` with 1-based line, 1-based column, and plain message for `piece.check` and the panel error card. Only a clean check proceeds to bytecode compilation through `Luau::compileOrThrow`.

A script that fails these checks gets one of two codes.

<!-- BEGIN generated registry codes piece src/runtime/interface_engine/ui_piece_check.cpp -->
| Code | Cause |
|---|---|
| `piece.ui_parse_error` | A `ui.luau` script exceeds the 256 KiB cap, fails Luau parsing or compilation, or uses `--!nocheck`, `--!nonstrict`, or `type function`. |
| `piece.ui_type_error` | A `ui.luau` script fails Luau strict static type checking against the built-in Caliper UI declarations. |
<!-- END generated registry codes piece src/runtime/interface_engine/ui_piece_check.cpp -->

A script that compiles can still fail in a frame. `UiVm` then stops the frame with one of these codes.

<!-- BEGIN generated registry codes program src/runtime/interface_engine/ui_vm.cpp -->
| Code | Cause |
|---|---|
| `program.ui_error` | A sandboxed UI piece raises a runtime Luau error or omits a callable `draw` export. |
| `program.ui_over_limits` | A sandboxed UI piece frame exceeds a per-frame resource guard: source reads, outbound commands, command arrays and buffers, scene views, source textures and scenes, area depth, or pick masks. |
| `program.ui_over_memory` | A sandboxed UI piece passes a memory limit: its Luau VM heap, or the native memory of one frame (draw lists, textures, staged scene data, state values). |
<!-- END generated registry codes program src/runtime/interface_engine/ui_vm.cpp -->

## Offscreen Gesture Replay and Gallery

`blueprint.check` accepts an optional `gestures` array that replays pointer, wheel, and keyboard actions offscreen without a window. The replay engine clones the live `ValueStore` and `StepHistory` and runs an isolated `BlueprintRuntime` instance. As a result, `state.set`, `picks.select`, and `cursor.*` writes propagate across panels in the same frame and never mutate the open session.

`expect_linked_change` checks each dependent companion `ui.area`, including when a sibling panel also changes. Replay excludes current and previous writer bounds where those areas cover the companion view. Area draw order determines which views cover others. Each affected companion area must change pixels in every changed input frame. An unrelated animation, a delayed update, or control movement alone cannot satisfy the check.

Replay records state, pick, cursor, parameter, and source reads inside each area. Static analysis also follows local values that a callback uses for a unique literal area name. Earlier reads do not apply to unrelated areas. Replay retains dependencies while the area ID remains present, which covers cached inputs. For repeated area names, dynamic area names, or computed dependencies, read linked inputs inside the area.

### Size and Data Probes

`blueprint.check` accepts `check_sizes: true` for its standard pair of window sizes, or an explicit `sizes` array of width-height pairs.

`check_bad_data: true` adds empty, NaN, constant, and oversized source probes at each selected size. The checker replaces resolved slots in an isolated copy. Tensor probes preserve shape when possible. Oversized probes represent truncated input. Tensor payloads reach the script-copy limit with complete rows, and all slots set the truncation flag.

The `checks` array contains the images and telemetry for each size and fixture. Expected empty and NaN inputs remain in those reports. Runtime errors and layout faults also enter the aggregate result and prevent reveal. Gesture replay uses real data at each selected size.

The `piece.ui_lint_slow_frame` warning identifies the panel or control, the measured phase, and the time and quality budget. A panel warning reports the slowest successful settle or gesture frame that exceeded its budget. Reduce the work in each frame or move it into a program. The warning does not prevent reveal.

The [Custom Interface Call Card](../reference/ui-call-card.md) lists every public declaration. [Instrument Design](../agents/instrument-design.md) defines the method and static token and gesture rules.

### Gesture Step Schema

Each entry in `gestures` names one pointer, wheel or keyboard operation. It gives the target in window pixels or as fractions of the content rectangle of a panel. The steps `wait` and `settle` let frames pass, and `settle` ends when every host animation reaches its target. A step can also require a link write and a pixel change in a linked panel on the same frame. The tool `tool_schema` returns the fields of an entry, with their limits and defaults, for the tool `blueprint_check` and the path `gestures` ([Tools](../agents/mcp-server.md#tools)).

Before a `down`, `click`, `drag`, or `wheel` step runs at a new pointer location, `BlueprintOffscreen` injects one hover frame. This pre-hover frame populates hit caches from the previous frame inside `VectorSurface` and embedded `UiSceneHost` views. After a release on `up`, `click`, or `drag`, the runner steps up to three extra frames while any GPU pick readback stays in flight.

### Same-Frame Link Verification

When `gestures` is present, `blueprint.check` returns a `replay` array with one entry per step. An entry holds the image after the step, the panels that changed and the result of the link check. Through Caliper MCP, `src/agent/mcp/tools.cpp` extracts each `png_base64` entry into a separate image block and strips base64 payloads from `structuredContent`.

On every rendered frame inside a step, the checker diffs `ValueStore` versions, key-space versions, `StepHistory` cursor state, and per-panel RGBA pixels. It builds a static dependency map per panel from declarative references, source history chains, shared key spaces, and program parameters. For UI panels, `analyze_ui_piece` collects AST reads of `state.get`, `picks.selection`, `picks.hovered`, `picks.version`, `cursor.get`, and active `key_spaces_used`. If a step mutates a link or key space that a sibling reads and zero siblings change pixels, `linked_changed` becomes `false`. The checker then appends `blueprint.lint_broken_link` to `lint` and sets `ok` to `false`. When `expect_linked_change` is `true`, the checker also emits `blueprint.lint_broken_link` if no link write occurs.

### Reference Gallery

The `tests/support/gallery/` folder stores reference PNG files at `960x600` and a manifest (`tests/support/gallery/manifest.json`) for visual regression checks. It holds baseline captures of the five MNIST exemplars (`exemplars/class_separation.png`, `exemplars/stroke_evidence.png`, `exemplars/decision_boundary.png`, `exemplars/digit_occlusion.png`, and `exemplars/spatial_robustness.png`) seeded from synthetic probe tensors. It holds a two-panel drag showcase (`gesture_replay/gesture_replay.blueprint.toml`), its scripted drag sequence (`gesture_replay/gestures.json`), and its `before.png` and `after.png` captures. For host motion, `tests/support/gallery/motion/` holds `motion.blueprint.toml`, `pieces/motion_tiles/1/`, `gestures.json`, `mid_flight.png`, and `settled.png`. It also holds `unified_drawing/unified_drawing.blueprint.toml` (`reference.png`) and `host_gestures/host_gestures.blueprint.toml` (`baseline.png`, `path_drag.png`, `plot_brush.png`, and `scene_lasso.png`). It also holds `linked_picks/linked_picks.blueprint.toml`, its hover replay (`linked_picks/gestures.json`), and its `baseline.png` and `hovered.png` captures.

Four bad-data furniture fixtures under `tests/support/gallery/furniture/` cover empty, NaN, constant, and oversized data at `960x600`.

The gallery tests run in `caliper_blueprint_runtime_gpu_gallery`, `caliper_blueprint_runtime_gpu_exemplars` and `caliper_blueprint_runtime_gpu_long`. The main suite `caliper_blueprint_runtime_gpu` excludes the gallery test files. Their test files are in `src/runtime/blueprint_runtime/tests/`. `tests/support/gallery/source_views/` adds `activation_1024.png` for a `1024x1024` activation tensor and `points_1m.png` for a `1,000,000`-point manifold in 3-D. The tests change the range and the camera. The peak Luau heap must stay smaller than one copy of the input tensor. The gallery manifest permits a pixel difference of at most `0.5%`.

Furniture gallery checks also verify zero runtime errors, zero clipped text and zero text overlap. To update the reference images after an intentional visual change, use `CALIPER_TEST_UPDATE_GALLERY=1` for the gallery, exemplar and long suites.

<!-- recipe -->
```sh
CALIPER_TEST_UPDATE_GALLERY=1 ctest --test-dir cmake-build-release -R '^caliper_blueprint_runtime_gpu_(gallery|exemplars|long)$'
```

## Native and WebAssembly Builds

In a native build with the UI stack, three C++17 static libraries separate the headless VM, vector graphics and the ImGui backend. This split keeps the dependency direction of [File Placement and Includes](code-conventions.md#file-placement-and-includes). Pure CPU unit tests thus run on macOS and Windows with no window or GPU.

1. **Headless Luau core target:** Links `Luau.Ast`, `Luau.Bytecode`, `Luau.Compiler`, `Luau.Config`, `Luau.Analysis`, and `Luau.VM` with zero Dear ImGui, GLFW, Metal, Vulkan, or LibTorch dependencies. It implements strict type checks, AST guards, bytecode compilation, the sandboxed VM, and custom allocator limits. Headless validation uses the VM. UI tests can also link `caliper_ui_imgui` or `caliper_ui_vector`.
2. **Shared UI binding target:** Links the headless Luau core target, Dear ImGui, ImPlot, and `sternbild::tokens`. The VM provides the Luau bindings. The ImGui target implements the corresponding backend operations. It also supplies `UiCheckpoint` stack recovery and the Sternbild error card. The native blueprint runtime links this target. The Emscripten build in `web/wasm/` compiles the same sources into `caliper_view_layer`.

Caliper Web uses the same C++ Luau runtime and ImGui and ImPlot bindings as Caliper App. The `caliper-views.wasm` module includes the blueprint runtime and draws the instrument page on one WebGPU canvas. The page reads its data through `page.snapshot`. The module also includes the Sternbild fonts, input code, theme, and WebGPU renderer. `web/wasm/emscripten-version.txt` pins the Emscripten version. When WebGPU is unavailable, the page shows a notice.

The browser session and viewer link both set `ctx.can_evaluate` to `false`. In the browser session, `ctx.app_evaluates` is `true` while the app window evaluates for the page. A piece can draw evaluation results from the app. It shows its read-only notice only when both fields are `false`. The browser session sends picks and cursor changes to the app, and a viewer page keeps them local.

Emscripten builds require native WebAssembly exceptions across Luau and every C++ binding unit. `Luau.VM`, `Luau.Compiler`, `Luau.Analysis`, and the binding library in `web/wasm/CMakeLists.txt` compile and link with `-fwasm-exceptions`. With `-fwasm-exceptions`, `luaL_error`, `LUA_ERRMEM`, and `Luau::ParseError` unwind cleanly and run C++ RAII destructors (such as `UiCheckpoint`) without WebAssembly module aborts.

The instrument page uses the Sternbild `ground` style through `sternbild::apply_style()`. Standalone `<caliper-view>` cards use `apply_page_style()` in `web/wasm/src/page_style.cpp`. That style paints `kPlate` over window and plot backgrounds.

## Pinned Luau Version and License

Caliper pins one immutable Luau release through a shared `FetchContent` helper in `cmake/Dependencies.cmake`. The root native build and `web/wasm/CMakeLists.txt` (via `CALIPER_DEPENDENCIES_DECLARATIONS_ONLY=ON`) consume that same pin and tarball hash. Native and WebAssembly builds thus execute identical bytecode and type-solver semantics.

<!-- by hand: cmake/Dependencies.cmake builds the Luau URL and digest for caliper_declare_archive(). -->
| Property | Pinned Value |
|---|---|
| Upstream Project | `luau-lang/luau` |
| Version and Git Tag | `0.748` |
| Tarball SHA-256 | `810b13d1480a7a2efa66fe356d7e551d2ba3548823a69a4df5a6597f2beb35e5` |
| Build Flags | `LUAU_BUILD_CLI=OFF, LUAU_BUILD_TESTS=OFF, LUAU_BUILD_WEB=OFF, LUAU_WERROR=OFF, LUAU_STATIC_CRT=OFF, LUAU_EXTERN_C=OFF, LUAU_BUILD_SHARED=OFF` |

The Luau tag identifies commit `3d91c9d5c280c95bfc4be63aac46012cf861d394`. The `FetchContent` helper in `cmake/Dependencies.cmake` verifies the archive with `URL_HASH SHA256=...`.

MIT License (`Copyright (c) 2019-2026 Roblox Corporation; Copyright (c) 1994-2019 Lua.org, PUC-Rio`)

The MIT License permits static use inside native Caliper App binaries and `caliper-views.wasm`. It is fully compatible with Caliper's Apache License 2.0.

## Panel and Control Library Mapping

Saved blueprints keep their eight frozen declarative `[[panel]]` primitives ([Panel Primitive Addition](panel-kind-addition.md)) and three active `[[control]]` kinds ([Control Kind Addition](control-kind-addition.md)). Built-in stock Luau pieces under `src/compute/programs/library/pieces/` implement every active primitive and control with Sternbild design tokens. Caliper deletes the six unused blueprint control kinds (`range`, `toggle`, `picker`, `text`, `segmented`, and `readout`) from the format and deletes all hard-coded C++ panel and control draw paths from `blueprint_runtime.cpp`, `blueprint_controls.cpp`, and `blueprint_transport.cpp`. Native Caliper App chrome (landing screen, docking, and panes) and C++ instruments over Instrument ABI stay native C++.

### Panel Primitives

Each frozen `blueprint::Primitive` uses a stock piece. Each piece in both tables has a `piece.toml` manifest and a `ui.luau` script.

<!-- BEGIN checked schemas frozen -->
| Frozen Panel Kind | Piece | Primary v1 Interface Surface |
|---|---|---|
| `series` | `panel_series@1` | `plot.begin`, `plot.line`, `plot.plot_to_pixels`, `plot.draw_*`, `cmd.run` |
| `heatmap` | `panel_heatmap@1` | `canvas.begin`, `canvas.image`, `canvas.rect`, `canvas.text`, `ui.tooltip`, `theme.colormap` |
| `points` | `panel_points@1` | `plot.begin`, `plot.scatter`, `plot.scatter3d`, `canvas.begin`, `cmd.run` |
| `histogram` | `panel_histogram@1` | `plot.begin`, `plot.bars`, `ui.tooltip` |
| `table` | `panel_table@1` | `ui.begin_table`, `ui.table_setup_column`, `ui.table_headers_row`, `ui.table_source_rows` |
| `image` | `panel_image@1` | `canvas.begin`, `canvas.image`, `canvas.rect`, `canvas.text`, `ui.tooltip` |
| `text` | `panel_text@2` | `canvas.begin`, `canvas.text`, `canvas.text_size` |
| `scene` | `panel_scene@2` | `scene.begin` (`delegate = true`), `scene.finish`, `canvas.begin`, `canvas.text` |
<!-- END checked schemas frozen -->

### Control Kinds

Each `blueprint::ControlKind` has a stock piece and a set of targets. In a target, `…` stands for a name or an ID.

<!-- BEGIN checked schemas control-bindings -->
| Kind | Piece | Targets | State and Command Binding |
|---|---|---|---|
| `slider` | `control_slider@2` | `param:…, value, state:…` | The piece draws `ui.slider`. A parameter uses `run.set_param`. A state change uses `state.set`. A commit sends the internal name `control.commit`, and the app submits `control.set` or `run.set_param` for it. An unbound slider keeps a local value. |
| `button` | `control_button@1` | `action:…, run:pause` | The piece draws `ui.button`. A press triggers the selected target. |
| `transport` | `control_transport@2` | `cursor` | The piece uses `ui.button`, `ui.combo`, a canvas for the cursor and `cmd.run` for transport commands. |
<!-- END checked schemas control-bindings -->

The six retired blueprint control kinds (`range`, `toggle`, `picker`, `text`, `segmented`, and `readout`) stay available inside `primitive = "ui"` panels through `ui.range`, `ui.toggle`, `ui.checkbox`, `ui.combo`, `ui.input_text`, `ui.segmented`, and `ui.text_mono` ([Controls](../builder/controls.md#custom-widgets-in-ui-pieces)).

## Alternatives

Caliper runs sandboxed Luau scripts over Dear ImGui and ImPlot in place of five alternative panel designs. Each panel design trades away frame determinism, GPU integration, static safety, or fast edit loops. For 2-D vector graphics, Caliper extends Dear ImGui `ImDrawList` instead of three external vector libraries.

### Embedded Web Views

Embedded HTML and JavaScript web views break the single-surface architecture of Caliper App. OS window composition places each native web view above the Metal view, thus Dear ImGui popups, tooltips, and menus clip behind it. Web views share no GPU buffers or textures with WGSL pieces, and every tensor transfer needs host copies.

Asynchronous IPC also moves HTML panels out of step with the `StepHistory` cursor, thus adjacent panels display different steps. Offscreen capture commands (`panel.render` and `caliper shot`) read only the Caliper App GPU surface and miss web view pixels completely. Each web view starts a separate renderer process per panel, which multiplies memory overhead and startup time. Embedded web views also conflict with Dear ImGui docking over keyboard focus and pointer capture. HTML panels then add a second design system of CSS and DOM rules beside Sternbild.

### JavaScript Engines

An embedded JavaScript engine such as QuickJS can bind to the same Dear ImGui and ImPlot APIs. QuickJS lacks a built-in type checker, thus `piece.check` misses type errors until a panel frame runs. Authors and agents then detect wrong argument types or absent fields only after they load the blueprint.

QuickJS also runs immediate-mode numeric loops more slowly than the Luau bytecode VM. Immediate-mode panels process arrays and emit hundreds of calls inside a 4 ms frame budget. Luau supplies both strict static analysis and fast bytecode execution inside one C++ library.

### Larger Declarative Schemas

A larger TOML and JSON schema can expose more layout containers, widget flags, and chart options. That schema still offers only a fixed widget menu. Authors cannot draw custom 2-D geometry, build bespoke domain interactions, or compute algorithmic layouts inside declarative tables. Every new visualization idea then waits for a C++ release and a schema revision.

### Python Widgets in the Training Script

Python UI code inside the training script runs with full OS privileges and no sandbox. Untrusted or foreign blueprints cannot safely execute arbitrary Python code on the local machine. The interface also couples to the training process, thus panels freeze or stop when the script pauses, crashes, or exits. Saved blueprints and offline recordings still need interactive panels in Caliper App and Caliper Web with no Python process.

### Guest WebAssembly and Live C++

Guest WebAssembly modules and live C++ plugins run near native speed, but both place a compiler inside every edit loop. Each panel edit needs an external toolchain such as `clang`, `rustc`, or Emscripten before Caliper loads the panel. External toolchains add build latency, setup failures, and binary compatibility hazards across macOS, Windows, and browsers. Luau avoids external compilers because `check_and_compile_ui_piece` checks and compiles `ui.luau` in memory in under a millisecond inside Caliper App and `caliper-views.wasm`.

### Vector Surface Renderers

Caliper evaluated four 2-D vector renderers on Apple M5 Max and Emscripten `6.0.13` with `-O3 -fwasm-exceptions`. Each native Metal test rendered a `1600x1200` physical RGBA8 target (`800x600` logical pixels at `2x` scale) with full GPU synchronization per frame. The benchmark scene mixed filled concave stars, stroked Bezier curves, and rotated rectangles and ellipses. Cubic curve strokes tested miter, bevel, and round joins across butt, round, and square caps. WebAssembly deltas measured compiled size above the baseline WebAssembly module.

<!-- by hand: The renderer projects document their builds, backends and text support. The Metal tests and WebAssembly builds in this comparison supply the measurements. -->
| Dimension | Extended `ImDrawList` (`caliper_ui::VectorSurface`) | ThorVG (`v1.1.4`) | NanoVG (`ce3bf745eb2d`) | Rive C++ Runtime (`9002816d0f81`) |
|---|---|---|---|---|
| License and build | Apache-2.0 in-tree over MIT Dear ImGui, CMake (C++17) | MIT, Meson (no CMake) | zlib, Premake4 or manual C | MIT, Premake5 and offline shaders |
| Backends | Native Metal, Vulkan, WebGPU | CPU `SwCanvas`, OpenGL, `WgCanvas` (`wgpu-native`) | OpenGL only upstream | Metal, Vulkan with PLS and interlock, WebGPU |
| WASM delta (raw / gzip-9) | `+30,575 B` / `+13,351 B` | Sw `+148,179 B` / `+57,359 B`, Wg `+180,062 B` / `+58,878 B` | `+18,363 B` / `+8,002 B` (core only) | `2,542,044 B` / `1,054,648 B` total (`@rive-app/webgl2@2.55.1`) |
| 60 fps capacity (`<= 16.67 ms`) | `35,840` (`16.55 ms`, `3.43M` verts, `59` draws, load `3.15`) | `6,144` 4-thread (`16.14 ms`, load `2.13`), `1,792` 1-thread | `24,576` (`16.44 ms`, `49,152` draws, load `2.05`) | Not benchmarked (retained `.riv` artboards) |
| `4.0 ms` panel capacity | `~7,800` (`4,096` in `1.94 ms`, load `3.76`) | `640` 4-thread (`3.71 ms`, load `1.88`) | `~5,100` (`4,096` in `3.03 ms`, load `1.53`) | Not benchmarked |
| Hit tests (`32,768` shapes) | `0.030 ms` (`0.90 ns` per shape), analytical CPU | `0.290 ms` (`8.84 ns` per shape), post-sync integer pixels | None built-in | Retained `Artboard::hitTest` |
| Text atlas | Shared Sternbild atlas (`ImDrawList`) | Separate `tvg::Text` SFNT loader | Separate `fontstash` and `stb_truetype` | Separate HarfBuzz and SheenBidi |
| Visual parity (`1600x1200`) | `39.02 dB` PSNR vs NanoVG, `35.52 dB` vs ThorVG | Reference CPU anti-aliasing | `39.02 dB` PSNR vs `ImDrawList` | Retained PLS anti-aliasing |

Extended `ImDrawList` through `caliper_ui::VectorSurface` builds under CMake (Apache-2.0 in-tree over MIT Dear ImGui) and runs natively on Metal, Vulkan, and WebGPU. Text shares the Sternbild font atlas with Dear ImGui.

At 60 fps, `caliper_ui::VectorSurface` drew `35,840` mixed primitives in `16.55 ms` across `3.43M` vertices and `59` draws at load `3.15`. Within a panel budget of `4.0 ms`, it reached about `7,800` primitives and rendered `4,096` primitives in `1.94 ms` at load `3.76`. Its WebAssembly module added `+30,575 B` raw (`+13,351 B` gzip-9) over the baseline WebAssembly module. Analytical hit tests on the CPU scanned `32,768` shapes in `0.030 ms` (`0.90 ns` per shape) with no prior rasterization. Test cards matched NanoVG at `39.02 dB` PSNR and ThorVG at `35.52 dB` PSNR.

ThorVG `v1.1.4` uses an MIT license and a Meson build without CMake support. It lacks native Metal and Vulkan backends, thus desktop `WgCanvas` requires `wgpu-native` beside `MTLDevice` and `VkDevice`. ThorVG `Paint::intersects` queries require a completed sync and inspect integer pixels.

Without file loaders, `SwCanvas` added `+148,179 B` raw (`+57,359 B` gzip-9) to WebAssembly, and `WgCanvas` added `+180,062 B` raw (`+58,878 B` gzip-9). On four-thread NEON `SwCanvas`, 60 fps capacity stopped at `6,144` primitives (`16.14 ms`, load `2.13`) and dropped to `1,792` single-threaded. Within `4.0 ms`, `SwCanvas` drew `640` primitives (`3.71 ms`, load `1.88`) because CPU rasterization and a `0.96-1.25 ms` upload floor capped throughput. Hit queries through `Paint::intersects` took `0.290 ms` across `32,768` shapes.

NanoVG (`ce3bf745eb2d`) uses the zlib license and adds `+18,363 B` raw (`+8,002 B` gzip-9) for its WebAssembly core alone. Upstream NanoVG targets OpenGL only and provides no Metal, Vulkan, or WebGPU backend and no built-in hit tests. Its stencil-then-cover pipeline emits two draw calls per primitive. On Metal, NanoVG reached `24,576` primitives at 60 fps (`16.44 ms`, load `2.05`) and about `5,100` within `4.0 ms`. At `24,576` primitives, that pipeline issued `49,152` draws and raised CPU encode cost.

Rive C++ Runtime (`9002816d0f81`) targets retained `.riv` artboards instead of immediate-mode draw calls. Its build relies on Premake5, offline shader compilation, and separate HarfBuzz and SheenBidi text libraries. On Vulkan, Rive requires pixel-local storage (PLS) and interlock extensions absent in `src/runtime/renderer/platform/vulkan_renderer_win.cpp`. Its published WebAssembly package (`@rive-app/webgl2@2.55.1`) ships a `2,542,044 B` raw (`1,054,648 B` gzip-9) module.

Caliper selects `caliper_ui::VectorSurface` (`src/runtime/interface_engine/ui_vector.h`), a C++17 vector surface over Dear ImGui `ImDrawList`. The hit tests, the tessellation and the triangle batch of the surface have their own files in the same folder. Each flush of the batch (`ui_vector_batch.h`) submits at most `16,384` triangles (`49,152` vertices) through `ImDrawList::PrimReserve` while `ImGuiBackendFlags_RendererHasVtxOffset` splits larger meshes cleanly. This chunk limit preserves the 16-bit `ImDrawIdx` ABI across Caliper App, Caliper JS, and Caliper SDK without a second GPU device. As a result, UI pieces share Sternbild fonts, one native GPU pipeline, fast analytical hit tests, and a `+13,351 B` gzip-9 WebAssembly delta.
