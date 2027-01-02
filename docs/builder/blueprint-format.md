# Blueprint Format

Blueprint format version 4 (`caliper_blueprint = 4`) is the unified format for instruments written as blueprints. Every blueprint begins with `caliper_blueprint = 4` and an optional `[instrument]` table (`"instrument"` in JSON) with no `id` key. The manifest `<stem>.caliper.toml` is the sole source of a saved blueprint instrument's ID. Earlier format versions (`0`, `1`, `2`, and `3`) are retired, and the reader refuses any version other than `4` with `blueprint.unsupported_version`. The JSON Schema is `src/core/blueprint/schema/caliper-blueprint-v4.schema.json` (`$id = "urn:caliper:schema:blueprint:v4"`), and Caliper MCP (`caliper-mcp`) serves it at `caliper://schema/caliper-blueprint-v4.schema.json`.

Whether a blueprint reads static workspace tables or connects to live tensors, step history, scenes, controls, state and GPU programs is a property of what the blueprint declares, not a separate blueprint subtype.

## Blueprint Keys

The root keys describe the instrument and its parts. The Type column gives the type or record name from the JSON Schema. Only the version is mandatory.

<!-- BEGIN checked schemas root -->
| Key | Type | Required | Content |
|---|---|---|---|
| `caliper_blueprint` | `4` | Yes | The [format version](#version-rules). |
| `instrument` | `instrument` | No | The title, description, [layout lock](#layout-lock) and extensions. |
| `source` | `Array (up to 64) of source` | No | Data sources, their [history](time-cursor.md) and transforms such as [window](time-cursor.md#window-step), [surface and path](operators.md). |
| `panel` | `Array (up to 64) of panel` | No | The views of the data. A panel can have [annotations](annotations.md) and a scene can have [entities](scene-entities.md). |
| `layout` | `layout_node` | No | The [shares of a split and the minimum size of a leaf](#layout-shares). |
| `control` | `Array (up to 64) of control` | No | [Controls](controls.md) and their targets, such as `state:<id>` and `cursor`. |
| `state` | `Array (up to 64) of state_var` | No | [State variables](state-and-references.md). |
| `program` | `Array (up to 16) of program` | No | GPU programs with [parameters](operators.md#program-parameters) and [tensor outputs](operators.md#tensor-output), or piece instances with pins, bindings and scene panels. |
| `piece` | `Array (up to 64) of piece` | No | [Inline pieces](#pieces). |
| `provenance` | `provenance` | No | The origin of the blueprint. |
| `x` | `extension` | No | Extensions. |
<!-- END checked schemas root -->

The following limits apply to arrays in each panel record.

<!-- BEGIN generated schemas panel-arrays -->
| Panel Key | Maximum | Panel Kinds |
|---|---|---|
| `annotation` | 64 | `series, heatmap, points, histogram, image, scene, ui` |
| `entity` | 64 | `scene` |
<!-- END generated schemas panel-arrays -->

A `scene` or `ui` panel can use `select` to write a pick field to a [state variable](state-and-references.md).
A scene panel also accepts `box` for the data box and `views` for saved views.
A series panel can show a [legend](annotations.md#legends-and-scale-bars).
A text panel uses `format` and `fields` for [bound text](bound-text.md).
The `closable` key on panels and controls sets [whether a user or command can close the component](#non-closable-components).

A binding reference can stand at some of these keys. [State and References](state-and-references.md#reference-places) lists the places.

## Version Rules

Every blueprint starts with `caliper_blueprint = 4` before its first table, and the canonical writers always emit `caliper_blueprint = 4`. The `[instrument]` table is optional and holds only optional `title`, `description`, `layout_locked`, and `x` keys. The reader accepts version `4` only and refuses any other version (including retired versions `0`, `1`, `2`, and `3`) with `blueprint.unsupported_version`.

A saved blueprint-based instrument in a workspace loads when its blueprint states `caliper_blueprint = 4`. Run `caliper install <folder>` to install a blueprint instrument into the user instruments folder. Caliper App refuses any other format version before it opens the instrument ([Refusal Messages](../reference/refusal-messages.md#blueprint-based-instruments)).

## Frozen Panel Primitives

The eight declarative panel primitives (`series`, `heatmap`, `points`, `histogram`, `table`, `image`, `text`, and `scene`) are frozen in `blueprint::kFrozenPanelPrimitives`, and Caliper adds no new declarative primitive. At runtime, Caliper lowers each frozen primitive to the newest version of its stock Luau UI piece ([Frozen Primitive Lowering](../development/panel-kind-addition.md#frozen-primitive-lowering)). The primitive `ui` hosts custom scripted panels ([UI Pieces](../development/piece-interfaces.md#panel-and-control-library-mapping)). The series and histogram use linear axes unless the blueprint selects a log scale, and the session and the app read this default from `kPanelLogDefault` in `src/core/session/panel_data.h`. The heatmap example uses the grid dimensions of the stock image example, and each axis shows cell indices.

Caliper App and `panel.data` use the same [sampling rules](../reference/limits.md) in `src/core/session/panel_sampling.h`. A heatmap uses a separate stride for each axis. An image uses the larger stride for both axes to keep its aspect ratio. A point plot uses one stride for all coordinates and attributes of a point.

Each histogram bin includes its lower edge. The last bin also includes the upper edge of the range. The histogram excludes nonfinite values and reports a separate count of finite values outside the range.

## Scene Panel

A panel with `primitive = "scene"` shows a live scene of the attached script. Its one slot, `scene`, is required. The slot holds `live:<scene name>`, the name that `catalog.list` gives for the scene, and not a source id. A scene panel with at least one [entity](scene-entities.md) needs no `scene` slot.

<!-- fragment: Supply the blueprint, its layout, and a live producer that publishes the model scene. -->
```toml
[[panel]]
id = "world"
primitive = "scene"
title = "Model"
bind = { scene = "live:model" }
options = { up = "+z", axes = true }
```

The schema gives the option names and types. A question mark identifies an optional field in a nested table. The runtime supplies the defaults.

<!-- BEGIN checked schemas scene-options -->
| Option | Schema Type | Runtime Default | Meaning |
|---|---|---|---|
| `up` | `+x, -x, +y, -y, +z, -z` | The scene's own | The axis that the view keeps upright |
| `view_camera` | `String (1 to 255) or {target?, distance?, azimuth?, elevation?}` | The scene's own | The initial [camera](scene-entities.md#camera-and-saved-views). Use an orbit table, a camera entity path or the name of a saved view. |
| `include` | `Array (1 to 64) of String (1 to 255)` | Every entity | Entity path patterns for the entities that the panel draws |
| `exclude` | `Array (1 to 64) of String (1 to 255)` | None | Entity path patterns for the entities that the panel omits after `include` |
| `labels` | `Boolean` | `true` | Whether the panel draws the entity labels |
| `axes` | `Boolean` | `true` | Whether the panel draws the axes and the ground grid |
| `scale_bar` | `Boolean` | `false` | Whether the panel draws a scale bar in the units of the scene |
| `legend` | `auto or Boolean` | See [Legends and Scale Bars](annotations.md#legends-and-scale-bars) | A scene accepts only `auto` at runtime. |
| `select` | `select` | None | A pick writes the value of a [field](scene-entities.md#pick-fields) to a state variable. Use `{ state, field }` with an optional `entity` path. |
| `box` | `auto or Array (3) of Number (above 0)` | `auto` | The proportions of the [data box](scene-entities.md#data-box) of the entities |
| `views` | `Array (1 to 16) of {name, target, distance, azimuth, elevation}` | None | A table for each saved camera view |
| `x` | `extension` | — | A table of extensions |
<!-- END checked schemas scene-options -->

An orbit table has the keys `target`, `distance`, `azimuth` and `elevation`. In a pattern, `*` matches one path segment and `**` matches any number of segments. A scene that the script does not send shows "Source offline", and the validator warns with `blueprint.unresolved_source`, because a live scene can come later.

In the app, the blueprint page draws the panel from the live scene of the attached script. A drag orbits the view, the wheel zooms, a click picks and a shift-drag selects. The panel sends its picks and selections to the event ring as `pick` and `select` events that carry its panel id. [Run Control and Events](../agents/run-control-and-events.md#events) describes the events. The command `panel.data` of a scene panel gives `{"scene": "<name>"}` and, for each entity, the shape, the minimum and the maximum of its arrays. It gives the values of an array of at most 4096 elements. It also gives the values of a longer array with one axis, up to the point limit of the command. The answer holds the programs of the panel too ([Caliper API](../agents/http-api.md#get-v0blueprint)).

The app and the browser use the defaults for labels and the scale bar in `SceneRectOptions` from `live_views_scene.h`. Each explicit option overrides only its own default.

## Controls

The array `control` holds the controls of the blueprint. A control acts on one target. A question mark identifies an optional key in a nested table.

<!-- BEGIN checked schemas fields control -->
| Key | Type | Required | Meaning |
|---|---|---|---|
| `id` | `String` | Yes | The id of the control. Panels and controls share one set of ids. |
| `kind` | `slider, button, transport` | Yes | The widget |
| `title` | `String (1 to 256)` | No | The label. |
| `closable` | `Boolean` | No | Whether a user or a command can close the control. |
| `bind` | `String (up to 320)` | Yes | The one target of the control |
| `options` | `{min?, max?, step?, log?, value?, speed?, keys?, x?}` | No | The options of the kind |
| `x` | `extension` | No | Extensions |
<!-- END checked schemas fields control -->

The label defaults to the `id`. The default for `closable` is `true`.

The `bind` string has one of these forms:

- `param:<name>` is a parameter that the script registered with `caliper.param` in Caliper Py.
- `action:<name>` is an action that the script registered with `caliper.action`.
- `run:pause` is the pause and the resume of the run.
- `value` is a value that the blueprint holds.
- `state:<id>` is a [state variable](state-and-references.md).
- `cursor` is the [time cursor](time-cursor.md#transport-control) of a `transport` control.

Blueprint format 4 keeps three active control kinds (`slider`, `button`, and `transport`) and lowers each one to a built-in stock UI piece (`control_slider@2`, `control_button@1`, and `control_transport@2`). [Controls](controls.md) describes each kind and lists the `ui.*` widgets in `primitive = "ui"` panels that replace the six retired kinds (`range`, `toggle`, `picker`, `text`, `segmented`, and `readout`).

The component kit reads the names of the built-in pieces from their `piece.toml` manifests. The text after `control_` identifies the control kind, and the text after `panel_` identifies the panel primitive. The kit selects the newest version with a UI script.

The stock scripts declare the properties that each control reads. The blueprint runtime supplies these properties through the functions in `src/runtime/blueprint_runtime/control_props.h`. The button and transport also carry the control ID for the runtime. The slider uses the unit interval and a linear scale when no bounds or scale apply. Its initial display value is the lower bound when no value exists. The transport uses the title width rule of the stock slider.

The control scripts supply commands to the readers in `control_props.h`. A slider supplies its value and the state of the edit. The blueprint determines the target of the slider or button. The run state determines whether a click pauses or resumes the run. The transport supplies a cursor action or a positive speed.

In the table, `…` stands for a name or an ID. Each kind also accepts the extension table `x`.

<!-- BEGIN generated schemas controls -->
| Kind | Targets | Options |
|---|---|---|
| `slider` | `param:…, value, state:…` | `min, max, step, log, value, x` |
| `button` | `action:…, run:pause` | `x` |
| `transport` | `cursor` | `speed, keys, x` |
<!-- END generated schemas controls -->

A slider bound to a parameter takes the range and the scale of the parameter when `min`, `max` or `log` is absent, and it sets the parameter while you drag it. The script clamps every value to its own range, thus a slider can show a narrower range but not a wider one. A slider bound to `value` holds its value, which starts at the option `value` or at `min`. A button bound to an action runs it. A button bound to `run:pause` pauses a run that runs and resumes a run that is paused. The app submits [run controls](../agents/run-control-and-events.md#run-commands) through the command queue with origin `ui`. They need no approval card. A slider sends previews as you drag it. The session publishes one `control` event for the final edit. The journal records the final value of a parameter. A slider value that only the session holds gets no journal entry.

The transport uses `CursorState::speed` in `core/session/history.h` when the blueprint omits the speed. The speed menu in `control_transport` gives the same number of steps per second for a standalone control.

## Programs

The array `program` holds at most 16 GPU programs. The script takes 16 programs for all instruments that the windows show, and a [shared program](../agents/gpu-programs.md#program-ids-in-the-script) counts one time. A program is WGSL source with a declaration of its inputs, its output and its limits. The keys are `id` (at most 55 characters), `title`, `wgsl` (at most 64 KiB), `entry`, `inputs` (at most 8, each `{var, source}` with a source `live:<name>`), `output`, `limits` (`time_ms`, `memory_mb` and `every`) and `workgroups`. The output `kind` is `geometry`, `pixels` or `tensor`. A geometry output names a scene `panel`, and optionally an `entity`, a `part` of `points` or `lines`, `max_count`, the `arrays` and a `style`. A pixels output has `width`, `height` and `format`. The validator checks the sandbox limits. For a geometry output, an unknown panel gives `blueprint.unknown_panel`. A known panel of the wrong kind gives `program.bad_target`. [GPU Programs](../agents/gpu-programs.md) describes the keys, the limits and what the script does with a program. A program that holds the key `piece` has another form, which the next section describes.

## Pieces

A program is either a one-pass program or an instance of a piece. An instance holds the keys `id`, `title`, `piece`, `bind`, `panel` and `params`. It holds none of the keys `wgsl`, `entry`, `inputs`, `output`, `limits` and `workgroups`, and a mix of the two forms is `program.form_mixed`. The key `piece` is a pin with `name`, `version`, `hash` and `from`. The key `from` is `library` (the default), `workspace` or `inline`. The key `bind` maps each input of the piece to `live:<tensor>` or to `program:<id>/<resource>`. The key `panel` names a scene panel, and a program of a piece that draws needs it. The key `params` gives each parameter a number or a binding reference, at most 16 names.

The top-level array `piece` holds inline pieces. Each one has the keys of a `piece.toml` manifest. Its `files` table can hold WGSL under `common`, `derive` and `draw` and Luau under `ui`. Two inline pieces may not share a name and a version. The validator checks each inline piece on its own, and a program that pins an inline piece draws only when the piece is whole. A pin that names a piece that its source lacks, or a hash that differs, does not make the blueprint invalid. The blueprint opens, and the state of the program is `refused` with `piece.missing` or `piece.hash_mismatch`. [Pieces](../agents/pieces.md) describes the manifest, the halves, the hash and the commands.

### Stock Panel Inputs

The function `stock_panel_input` in `blueprint_runtime.cpp` declares the properties and source slots of the stock panel scripts. A script can also run without a blueprint. An unnamed series then uses `x` in the tooltip. The session uses `step` for an unbound sample index. A points host can supply depth bounds, but the script uses the source for depth. The runtime limits the columns to the capacity of `panel_table` to keep row and header indices equal.

The function `apply_panel_selection` reads the commands from `panel_series` and `panel_points`. Each command gives a range or a rectangle in plot coordinates, or clears the selection of the current panel.

The panel host in `ui_piece_frame.cpp` supplies the Shift key, hover, click and button states for both plots. The series and points scripts read those states on the same frame.

The table uses the column widths from `stock_panel_input` when available. The runtime measures the small header and up to 200 rows of values. It rounds the cell padding separately. If a width is absent or invalid, `panel_table` uses the regular header font and rounds the sum once.

## Old Stage Tables

Library pieces replace the old `stage` array. A blueprint with a `[[stage]]` table opens without that stage. The report gives one `blueprint.stage_replaced` warning per table at `stage[<index>]`. Each message identifies the stage's kind, entity, and panel, and explains the replacement piece. The next save omits the stage and its review hash. Review hashes for programs stay in the blueprint.

## Provenance

The table `provenance` marks a blueprint from someone else. It has `foreign` (true), `from` (a text that names the origin) and `reviewed`, a list of `{target, sha256}`. A target is `program:<id>`, and the hash is the SHA-256 of its WGSL. In a foreign blueprint, a program runs only when its hash is in `reviewed`, and else its state is `review`. A blueprint without `provenance` is the person's own. Only `provenance.approve` writes `provenance`. It adds the hash of a program to `reviewed` when the person approves the program on its review card. `blueprint.set_text` refuses a text whose `provenance` differs from the open blueprint's with `blueprint.provenance_locked`.

## Control Layout

A control is a leaf of the layout, as a panel is. A leaf is an id, and the id names a panel or a control. The commands `layout.place` and `layout.set` accept control ids. In a vertical split, a control leaf takes the height of one control row.

Without `layout`, a single panel stands alone and multiple panels form a vertical split. With both panels and controls, the default root splits vertically into the panels and a row of controls in declaration order. With controls alone, the row is the root. A single control is a leaf and not a split. The validator warns with `blueprint.unplaced_panel` for a control that the layout does not place.

## Layout Shares

A split takes the key `shares`: one positive number for each child. It replaces `ratio`, and a split with both is `blueprint.bad_layout`. A leaf may be a table `{ panel = "<id>", min = [columns, lines] }`, whose minimum is in characters and lines of the text scale, from 4 to 400 each.

<!-- fragment: Supply the blueprint and the panels that the layout names. -->
```toml
[layout]
split = "vertical"
shares = [6, 3, 1]
children = [
  { split = "horizontal", shares = [3, 2], children = [{ panel = "world", min = [48, 20] }, "detail"] },
  "loss",
  { split = "horizontal", children = ["lr", "pause", "transport", "now"] },
]
```

Each child first gets its minimum. The rest of the space goes to the children in proportion to their shares. A child whose share falls below its minimum keeps the minimum, and the other children share the rest again. When the minimums do not fit, the children share the space in proportion to their minimums. The result has whole pixels. A control leaf keeps its height. The command `layout.set` takes the nodes with `shares` and `mins`.

## Non-Closable Components

A panel or a control accepts the optional boolean key `closable`. The default value is `true` when the key is absent. Set `closable = false` to keep a required component open during a session.

<!-- fragment: Supply the blueprint, its layout, and a live producer that publishes the MNIST scene. -->
```toml
[[panel]]
id = "probe"
primitive = "scene"
title = "MNIST Probe"
closable = false
bind = { scene = "live:mnist" }
```

When `closable` is `false`, the app hides the close button and ignores the Delete key. The browser page has no close button. The command `panel.remove` fails with `panel.not_closable`, and `control.remove` fails with `control.not_closable`. Set `closable` to `true` or `null` with `panel.patch` or `control.patch` before you remove the component.

## Layout Lock

The `[instrument]` table accepts the optional boolean key `layout_locked`. The default value is `false` when the key is absent. Set `layout_locked = true` to lock the whole instrument.

<!-- fragment: Supply the rest of the blueprint with its version, layout, and panels. -->
```toml
[instrument]
title = "MNIST Probe"
layout_locked = true
```

When `layout_locked` is `true`, every panel and control becomes non-closable and the layout stays fixed. The app hides panel close buttons, disables title strip drags and disables divider drags. The browser page also shows `layout locked` in its status bar. The commands `panel.create`, `panel.remove`, `control.create`, `control.remove`, `layout.place` and `layout.set` fail with `layout.locked` (with `where` set to `"instrument.layout_locked"`). Use `layout.lock` with `locked = false`, or click Lock Layout in the page bar, to unlock the instrument.

## Control Commands

The commands `control.create`, `control.patch` and `control.remove` edit the open blueprint as the panel commands do. Each one has a dry run, a diff, review for the origins that have it on, one undo step and a journal entry.

[Blueprint Control Commands](../reference/mcp-commands.md#blueprint-control-commands) lists the arguments. A new control goes beside a panel or a control that the call names. Without a place, the control joins the row of controls under the layout. `control.patch` takes a merge patch: a key set to null is removed, and the id cannot change. `control.remove` also removes the control from the layout. [Interactive Controls](../reference/refusal-codes.md#interactive-controls) lists the codes.

## Validator Codes

The parser reports `blueprint.unknown_control_kind` for a control outside the [supported kinds](controls.md#control-kinds).
The validator then checks the target, options and binding of each control.
A malformed control binding or a scene slot without `live:<name>` gives `blueprint.bad_binding`.
A control and a panel with the same ID give `blueprint.duplicate_id`.
If a layout leaf names neither a panel nor a control, the validator gives `blueprint.unknown_panel`.

If a slider specifies both bounds, `min` must be below `max`. A supplied `step` must be positive.
For a logarithmic slider, a supplied `min` must also be positive. A violation gives `blueprint.out_of_range`.

A blueprint can have at most 64 controls and 16 programs. Each scene panel can have 64 patterns in each of its `include` and `exclude` lists.
A count above a limit gives `blueprint.too_many`.

The registry lists these codes for the general validator.
The current validator never returns `blueprint.unsupported_control` because Caliper lowers all supported control kinds to stock UI pieces.

<!-- BEGIN generated registry codes blueprint src/core/blueprint/validate.cpp -->
| Code | Cause |
|---|---|
| `blueprint.bad_binding` | A panel, entity, or control bind string breaks required syntax or target rules. |
| `blueprint.bad_id` | A blueprint identifier breaks `[a-z][a-z0-9_-]{0,63}` or naming rules. |
| `blueprint.bad_transform` | A source transform step declares contradictory, incomplete, or invalid transform parameters. |
| `blueprint.bad_value` | A blueprint field holds an invalid keyword, malformed string, non-UTF-8 text, or disallowed value. |
| `blueprint.cycle` | Derived blueprint sources form a circular `from` dependency graph. |
| `blueprint.duplicate_id` | Two blueprint items share an ID in a namespace that requires unique identifiers. |
| `blueprint.duplicate_placement` | The blueprint layout places the same panel or control more than once. |
| `blueprint.internal` | The blueprint parser, patcher, or validator catches an unexpected internal exception. |
| `blueprint.missing_key` | A blueprint table, transform, annotation, or piece pin omits a required key. |
| `blueprint.missing_slot` | A panel or scene entity omits a required data slot. |
| `blueprint.not_portable` | A catalog source lacks a wire form and runs in Caliper App, not in Caliper Web. |
| `blueprint.out_of_range` | A numeric value in the blueprint falls outside minimum, maximum, or safe-integer bounds. |
| `blueprint.slot_mismatch` | A source in a panel or entity slot has an incompatible data kind or tensor shape. |
| `blueprint.source_form` | A blueprint source declares none or more than one of `catalog`, `sql`, and `from`. |
| `blueprint.too_many` | The blueprint exceeds a count limit for values, panels, sources, controls, programs, or items. |
| `blueprint.unknown_column` | A panel slot names a column absent from the bound tabular source. |
| `blueprint.unknown_option` | A panel, control, entity, or annotation declares an option key unsupported by that kind. |
| `blueprint.unknown_panel` | A layout leaf, reference, or target names a panel ID absent from the blueprint. |
| `blueprint.unknown_slot` | A panel or entity declares a slot absent from that primitive or entity kind. |
| `blueprint.unknown_source` | A derived source, panel, entity, or control names a source ID absent from the blueprint. |
| `blueprint.unplaced_panel` | The explicit layout tree omits a declared panel or control, so Caliper App does not draw it. |
| `blueprint.unresolved_source` | The catalog or live stream lacks metadata for the source, so the validator skips shape checks. |
| `blueprint.unsupported_control` | The control kind matches the schema, but this build of Caliper App does not draw it. |
| `blueprint.unsupported_version` | The blueprint declares a `caliper_blueprint` format version that this reader does not support. |
| `blueprint.unused_source` | No panel or derived source references the declared blueprint source. |
<!-- END generated registry codes blueprint src/core/blueprint/validate.cpp -->

## Interactive Codes

The checks below cover controls, layout, references, history and operators.
Two controls that write one state variable cause a warning. The other examples describe errors.
[State and References](state-and-references.md#reference-errors) gives the reference rules.

<!-- BEGIN checked registry cases blueprint src/core/blueprint/validate_*.cpp -->
| Code | Example |
|---|---|
| `blueprint.bad_layout` | A layout mixes two exclusive keys. |
| `blueprint.bad_reference` | A reference names two inputs. |
| `blueprint.control_mismatch` | A control has a target or an option for another kind. |
| `blueprint.history_not_allowed` | A source that is not a live tensor declares `history`. |
| `blueprint.no_history` | A `window` reads a source that keeps no steps. |
| `blueprint.not_built` | A heatmap or image has annotations. A panel other than a series panel sets `legend` to a Boolean. A non-scene panel sets `scale_bar`. |
| `blueprint.operator_shape` | An operator receives an input of the wrong rank or a column past the last one. |
| `blueprint.reference_cycle` | The bounds of a control depend on its own value. |
| `blueprint.reference_in_history` | A `window` reads a source whose steps use a reference. |
| `blueprint.reference_not_allowed` | A reference replaces a literal ID. |
| `blueprint.reference_type` | A slice index refers to text. |
| `blueprint.state_writers` | Two controls write one state variable. |
| `blueprint.unknown_control` | A reference names a control outside the blueprint. |
| `blueprint.unknown_field` | A reference reads a field that the pick lacks. |
| `blueprint.unknown_state` | A reference names an absent state variable. |
<!-- END checked registry cases blueprint src/core/blueprint/validate_*.cpp -->

A selection that names an absent panel gives `blueprint.unknown_panel`.
A syntax error in bound text gives `blueprint.bad_format`.
If the fields of `struct Params` differ from the declared parameters, the program gives `program.params_mismatch`.

## Piece Codes

A program must use either a piece pin or the one-pass form. A mix gives `program.form_mixed`.
A program that pins an inline piece with a draw or UI half requires `panel`. An absent key gives `blueprint.missing_key`.
An unknown panel gives `blueprint.unknown_panel`. A panel of the wrong kind gives `program.bad_target`.

A pin hash requires `sha256:` and 64 lowercase hexadecimal digits. Each parameter name must be a WGSL name.
A violation of either rule gives `blueprint.bad_value`. More than 16 parameters give `blueprint.too_many`.
Two inline pieces with the same name and version give `blueprint.duplicate_id`.
For an inline piece, check the name, manifest and imports if you get `piece.bad_name`, `piece.bad_manifest` or `piece.unknown_import`.

Use `live:<tensor>` or `program:<id>/<resource>` for a binding.
An invalid form or an absent program gives `piece.bad_binding`.
A program that reads its own resource gives `piece.cycle`.
[Pieces](../agents/pieces.md#refusals) also lists the program codes for passes, resources and shaders.

<!-- BEGIN generated registry codes piece src/compute/programs/pieces.h -->
| Code | Cause |
|---|---|
| `piece.bad_binding` | A piece input is unbound, unknown, or incompatible with the tensor dtype, rank, or layout. |
| `piece.bad_manifest` | A `piece.toml` manifest breaks key, range, count, half-presence, or identifier rules. |
| `piece.bad_name` | A piece name breaks `[a-z][a-z0-9_]{0,31}` or sets a version outside `1..1000000`. |
| `piece.bad_path` | A piece file path leaves the piece folder, follows a symlink, exceeds size caps, or uses bad characters. |
| `piece.cycle` | Piece dependencies or program buffer-input links form a cycle. |
| `piece.exists` | The workspace already stores a piece with that name and version. |
| `piece.hash_mismatch` | The pinned SHA-256 hash disagrees with the resolved piece manifest and WGSL files. |
| `piece.in_use` | Caliper App refuses piece removal because the open blueprint, a saved instrument, or undo history needs that version. |
| `piece.missing` | A blueprint program pins a piece name and version absent from the library and workspace. |
| `piece.not_found` | No library, workspace, or inline piece matches the requested name, version, or file. |
| `piece.read_only` | Only workspace versions permit removal with `piece.remove`. |
| `piece.unknown_import` | A piece imports an unknown library module or calls an item absent from that module. |
<!-- END generated registry codes piece src/compute/programs/pieces.h -->
