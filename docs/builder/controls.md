# Controls

A control is a widget in the blueprint that acts on one target. [Blueprint Format](blueprint-format.md#controls) lists the keys of the `control` table and the forms of `bind`. Blueprint format 4 keeps three active control kinds (`slider`, `button`, and `transport`) and lowers each kind to a built-in stock UI piece.

## Control Kinds

In a target, `…` stands for a name or an ID. The option `x` holds extensions.

<!-- BEGIN checked schemas stock-controls -->
| Kind | Targets | Options | Value | Piece |
|---|---|---|---|---|
| `slider` | `param:…, value, state:…` | `min, max, step, log, value, x` | Number. A state target must have type `integer` or `number`. | `control_slider@2` |
| `button` | `action:…, run:pause` | `x` | None | `control_button@1` |
| `transport` | `cursor` | `speed, keys, x` | The cursor | `control_transport@2` |
<!-- END checked schemas stock-controls -->

If the file reader or the editor finds an unknown option, its message lists the control options.

A button with the target `run:pause` reads **Pause** while the run goes on and **Resume** in the states `pausing` and `paused`. A press on **Resume** in the state `pausing` cancels the pause.

A control bound to a state shows the value of the state, thus `state.set` moves it too. Each `[[control]]` table accepts `closable = false` to prevent close commands (`control.not_closable`). When `[instrument]` sets `layout_locked = true`, every control stays non-closable until the layout unlocks (`layout.locked`).

The `min` and `max` options of a slider may be [references](state-and-references.md#reference-places). The control `step_pick` in the example below reads the first and the newest step of the cursor:

<!-- fragment: Supply the blueprint and the cursor state with its first and latest steps. -->
```toml
[[control]]
id = "step_pick"
kind = "slider"
title = "Step"
bind = "state:step"
options = { min = { state = "cursor", field = "first" }, max = { state = "cursor", field = "latest" }, step = 1 }
```

## Control Values

The command `control.set` sets the value of a slider that is bound to `value` or to a state, as a person's edit does. It adds the same `control` event with the origin of the caller. A control bound to a parameter, an action, the run, or the cursor takes its own command, and `control.set` refuses it with `control.not_settable`. A slider drag adds one event when the drag ends. When a command of a control is refused, the tooltip of the control shows the reason until a later command of that control succeeds.

## Transport

A `transport` control moves the [time cursor](time-cursor.md#transport-control). A blueprint holds at most one transport, and a second one is `blueprint.too_many`.

## Custom Widgets in UI Pieces

Six control kinds (`range`, `toggle`, `picker`, `text`, `segmented`, and `readout`) left the blueprint format, and the parser refuses them with `blueprint.unknown_control_kind`. Their interactive widgets stay available inside `primitive = "ui"` panels ([UI Pieces](../development/piece-interfaces.md#layout-and-widgets)), and formatted values also render in `primitive = "text"` panels ([Bound Text](bound-text.md)).

<!-- by hand: The table recommends UI replacements for retired controls. -->
| Retired Blueprint Kind | UI Piece Replacement |
|---|---|
| `range` | `ui.range(label, lo, hi, min, max, opts?)` |
| `toggle` | `ui.toggle(label, value)` or `ui.checkbox(label, value)` |
| `picker` | `ui.combo(label, current, items)` |
| `text` | `ui.input_text(label, value, opts?)` |
| `segmented` | `ui.segmented(label, current, items)` |
| `readout` | `ui.text_mono(text)` or a `text` panel with `format` and `fields` |
