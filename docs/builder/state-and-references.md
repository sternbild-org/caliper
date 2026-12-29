# State and References

A state variable is a named value of the blueprint. Controls and picks write it, and panels read it through references to filter, highlight, recolor or retarget. A binding reference is a small table that stands where the blueprint takes a literal. Caliper evaluates it, and the script never sees it. A reference thus changes what a panel shows at once, also while the run is paused.

## State Table

The declaration of a state variable is part of the blueprint, and the blueprint saves it. The current value belongs to the session, and the blueprint never saves it. Each instrument has its own values. A value starts at the default when you open the instrument for the first time in the open project. It stays when you open another instrument and return, when you rename the instrument, and when you save a draft for the first time. It ends when you remove the instrument, close the project or quit Caliper App. Controls bound to `value` and picks follow the same rule. The kept results of an evaluation source also stay with their instrument when no window shows it, but the memory budget removes these results first ([Step History](time-cursor.md#step-history)).

<!-- fragment: Supply the blueprint for these state tables. -->
```toml
[[state]]
id = "token"
title = "Token"
type = "integer"
default = 0
min = 0
max = 63

[[state]]
id = "measure"
type = "text"
default = "raw"
choices = ["raw", "zscore"]
```

<!-- BEGIN generated schemas fields state_var -->
| Key | Type | Required |
|---|---|---|
| `id` | `String` | Yes |
| `title` | `String (1 to 256)` | No |
| `type` | `number, integer, boolean, text, range, list` | Yes |
| `scope` | `session, window, question` | No |
| `default` | `Any` | No |
| `min` | `Number` | No |
| `max` | `Number` | No |
| `choices` | `Array (1 to 1,024) of String (up to 1,024) or Number` | No |
| `x` | `extension` | No |
<!-- END generated schemas fields state_var -->

Each state needs a unique id. The time cursor reserves the id `cursor`. A control or legend can show the title. Use `x` for extensions.

The default must fit the type and its bounds or choices. The minimum and maximum bound a number, integer or range. Choices restrict text, integers or the text items of a list.

The title defaults to the id. If you omit `default`, Caliper uses 0, `false`, the first choice, an empty text, `[min, max]` or an empty list, as applicable.

A blueprint holds at most 64 state variables. A text value has at most 1,024 bytes and a list has at most 256 items. A default outside the bounds or the choices is `blueprint.out_of_range`. Two state variables with one id are `blueprint.duplicate_id`, and more than 64 are `blueprint.too_many`.

## State Scopes

Use the optional scope in the [State Table](#state-table) to declare who shares a value. Each `[[state]]` table has its own declaration. The JSON form uses the same key.

Use `session` for a change to the run or instrument. Both windows show one value. Use `window` for a view of data that the session already has. Two windows can select different steps from the same history. Use `question` for a request that needs a new model evaluation for one person.

An omitted scope means `session`, even if other states declare a scope. If the instrument declares no scopes, each state keeps one session value and the existing piece checks apply.

The [piece check](../agents/pieces.md#state-writes) compares the intended scope of a write with the declaration. These declarations describe intent only. They do not change the state store, isolate windows or start evaluations.

## State Writers

Three things write a state variable:

- A control with `bind = "state:<id>"`. A control kind that does not fit the type is `blueprint.control_mismatch`.
- A pick in a panel with the option `select = { state = "<id>", field = "<pick field>", entity = "<path>" }`. Each pick writes that field of the pick. The key `entity` is optional.
- The command `state.set`.

Two controls that write one state variable give the warning `blueprint.state_writers`. A pick and a control may write one variable, because every view shows the same selection.

A control preview sends no event. The final write sends a `state` event if the value differs from the value before the preview. [Events](../agents/run-control-and-events.md#events) lists its keys. The writer is a control id, a panel id or the command name.

## State Readers

A reader names the state variable in a reference. These are the four uses:

- **Filter.** A `slice` step reads `{ state = "token" }` as its index or its start.
- **Highlight.** An entity option `highlight = { state = "token", along = "column" }` draws the items with that index in the annotation color.
- **Recolor.** An option `colormap = { state = "palette" }` reads a text state whose choices are colormap names.
- **Retarget.** A slot reads a text state whose choices are source ids, and the panel shows the chosen source.

```toml
--8<-- "src/core/blueprint/tests/test_codec_interactive.cpp:retarget"
```

A retarget state whose choices are not all source ids is `blueprint.reference_type`.

## Reference Forms

Exactly one of the keys `control`, `selection` and `state` names the input.

<!-- fragment: Choose one input form and supply its IDs from the blueprint. -->
```text
{ control = "<control id>" [, default = <literal>] }
{ selection = "<panel id>" [, field = "<pick field>"] [, entity = "<entity path>"] [, default = <literal>] }
{ state = "<state id>" [, field = "<field>"] [, default = <literal>] }
```

<!-- BEGIN checked schemas forms -->
| Form | Reads |
|---|---|
| `control` | The current value of a control. For a parameter control, the session reads the last value from the script. A blueprint annotation uses the pending value first if one exists. |
| `selection` | One field of the last pick in the panel, as [Pick Fields](scene-entities.md#pick-fields) lists them. With `entity`, only a pick on that entity counts. |
| `state` | The current value of a state variable. A range state takes `field` with `lo` or `hi`. The built-in state `cursor` takes the fields of the [time cursor](time-cursor.md#cursor). |
<!-- END checked schemas forms -->

A reference without a value, such as a selection before the first pick, gives its `default`. Without a `default`, a step waits and its panel shows "Waiting for input". An option keeps its own default, and a bound text shows a dash. A `default` is a literal of the type that the place takes, and a reference never holds another reference.

## Reference Places

A reference stands only where its value changes data and never changes the shape of the blueprint. Thus the validator checks the blueprint once, and a new value never makes a blueprint invalid.

Each path starts at the named JSON Schema record. An asterisk means any entry of a map. The suffix `[]` means an array element.

<!-- BEGIN generated schemas places -->
| Schema Record | Reference Paths |
|---|---|
| `bound_fields` | `*` |
| `transform_slice` | `index, start, stop, step` |
| `transform_window` | `start, stop, steps` |
| `panel_series` | `bind.x, bind.y, options.x_range, options.y_range` |
| `panel_heatmap` | `bind.values, options.colormap, options.range` |
| `panel_points` | `bind.x, bind.y, bind.z, bind.positions, bind.color, bind.size, options.colormap` |
| `panel_histogram` | `bind.values, options.range` |
| `panel_table` | `bind.rows` |
| `panel_image` | `bind.values, options.colormap, options.range` |
| `panel_text` | `bind.value` |
| `panel_scene` | `bind.scene` |
| `panel_ui` | `bind.*` |
| `control` | `options.min, options.max` |
| `annotation` | `value, range[], range, at[], at.index, at` |
| `entity` | `bind.*` |
| `entity_options` | `colormap, vmin, vmax, highlight, visible` |
| `params` | `*` |
<!-- END generated schemas places -->

The `slice` and `window` steps take integers. A panel range takes a pair or a reference to a range.
A colormap reference reads a state whose choices are colormap names.
A slot reference reads a state whose choices are source IDs.
The slot names depend on the panel primitive. A UI panel or an entity can use a map of slots.

Entity options take numbers for `vmin` and `vmax`, an item for `highlight` and a Boolean for `visible`.
An annotation can refer to a number, a range or a position. It can also refer to one endpoint, coordinate or entity index.
Each entry of `fields` in bound text or an annotation can refer to a value of any type.
The slider options `min` and `max` and each entry of program `params` take numbers.

Every other key takes a literal: ids, kinds, `from`, `catalog`, the axes of a step, the parameters of an operator, `history`, poses and the layout. A reference there is `blueprint.reference_not_allowed`.

## Re-Evaluation

Each control, each state variable, the last pick of each panel, the cursor and each source has a version. A change gives it a new version. At each frame, Caliper compares the versions of the inputs that a panel reads. When one of them changed, the panel evaluates again, at most once in a frame. A slider drag thus costs one evaluation for each frame, and the last value wins. The steps of a chain before the first step that reads the changed input keep their cached results.

A changed program parameter goes to the script in the message `PROGRAM` with the op `params`, and it applies at the next pass.

## Reference Errors

<!-- BEGIN checked registry cases src/core/blueprint/validate_references.cpp -->
| Code | Meaning |
|---|---|
| `blueprint.bad_reference` | No input key or two of them, an unknown key, a nested reference, or a `default` of the wrong type |
| `blueprint.reference_cycle` | The options of a control read, directly or through state, the value that the control writes |
| `blueprint.reference_not_allowed` | A reference at a key that takes only a literal |
| `blueprint.reference_type` | The type of the value does not fit the place |
| `blueprint.unknown_control` | The control id is not a control of the blueprint |
| `blueprint.unknown_field` | The field does not exist for that control kind, state type or pick |
| `blueprint.unknown_state` | The state id is not a state variable of the blueprint and not `cursor` |
<!-- END checked registry cases src/core/blueprint/validate_references.cpp -->

A selection that names a panel outside the blueprint gives `blueprint.unknown_panel`. A `window` that reads a source whose steps use a reference gives `blueprint.reference_in_history`.

A cycle through a control whose bounds read its own value is `blueprint.reference_cycle`, and its message names each item on the cycle. A pick writes state only on a person's input or a command, never during evaluation.
