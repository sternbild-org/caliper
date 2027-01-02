# Scene and State Tools

An agent uses [Caliper MCP](mcp-server.md) to edit the open blueprint in Caliper App and change the state of the session. The builder pages describe what each key does. [Tools](mcp-server.md#tools) tells you where to find the arguments, result and codes of each tool.

## Tool Kinds

The table lists the tools in the order of the [command table](../development/command-addition.md#command-rules-and-tool-order). An edit changes the open blueprint. Like `panel.create`, it has a dry run, a diff, an undo step, a journal entry and a review for its origin. A change moves the cursor or sets a value in the session. Each mode except read only runs a change at once. A read changes nothing.

By default, the journal records each completed `state.set`, `control.set`, `selection.set`, `cursor.set` and `cursor.step` from chat, inline chat, Caliper MCP or Caliper API. The same rule applies to [model evaluation](run-control-and-events.md#read-only-model-evaluation). Each entry has its own time and origin, even for two commands in quick succession. Requests from a piece or a person at a window add no entry. None of these commands changes undo or redo.

<!-- BEGIN generated commands tools layout control state selection entity annotation cursor camera -->
| Tool | Kind | Purpose |
|---|---|---|
| `layout_place` | `edit` | Places a panel or control beside or in tabs or returns an approval ID at once. |
| `layout_set` | `edit` | Replaces the blueprint split and tab layout tree or returns an approval ID at once. |
| `layout_lock` | `edit` | Locks or unlocks the blueprint layout for edits or returns an approval ID at once. |
| `control_create` | `edit` | Adds a slider, button, or transport control or returns an approval ID at once. |
| `control_patch` | `edit` | Patches a control kind, title, target, or range or returns an approval ID at once. |
| `control_remove` | `edit` | Removes a closable control from the blueprint or returns an approval ID at once. |
| `state_create` | `edit` | Adds a typed shared blueprint state variable or returns an approval ID at once. |
| `state_patch` | `edit` | Patches a blueprint state variable or its bounds or returns an approval ID at once. |
| `state_remove` | `edit` | Removes an unused blueprint state variable or returns an approval ID at once. |
| `state_set` | `change` | Sets the current session value of a shared state variable in the active blueprint. |
| `state_get` | `read` | Reads the current values, defaults, writers, and readers of blueprint state variables. |
| `control_set` | `change` | Sets the current session value of a slider control bound to a value or state. |
| `selection_set` | `change` | Selects or clears an entity item or piece item in a blueprint panel. |
| `selection_get` | `read` | Returns the picked item fields of the current selection in a blueprint panel. |
| `entity_set` | `edit` | Adds or replaces a 3D scene panel entity or returns an approval ID at once. |
| `entity_remove` | `edit` | Removes a 3D scene entity by path from a panel or returns an approval ID at once. |
| `annotation_set` | `edit` | Adds or replaces a panel annotation or marker or returns an approval ID at once. |
| `annotation_remove` | `edit` | Removes an annotation by ID from a panel or returns an approval ID at once. |
| `cursor_get` | `read` | Returns the step history cursor position, playback state, and retained source ranges. |
| `cursor_set` | `change` | Moves the step history cursor or updates live follow, playback, and speed. |
| `cursor_step` | `change` | Advances or rewinds the step history cursor by a signed step count. |
| `camera_get` | `read` | Returns the current 3D orbit camera pose and saved presets of a scene panel. |
| `camera_set` | `change` | Moves the 3D orbit camera of a scene panel to a pose or named preset. |
| `camera_save` | `edit` | Saves a 3D scene panel camera pose as a preset or returns an approval ID at once. |
<!-- END generated commands tools layout control state selection entity annotation cursor camera -->

## Entity Commands

The entity is a table with a `path` and the other keys of an [entity](../builder/scene-entities.md#entity-table). `entity_set` creates the entity or replaces the entity with the same path, and `entity_remove` removes it. Both work only on a scene panel. [Scene Entity Commands](../reference/mcp-commands.md#scene-entity-commands) lists the arguments.

`panel_data` of a scene panel gives the arrays of each entity as slots. The `x` and `y` slots of a surface hold the axes. A wrong shape or length shows as the code `entity.shape` or `entity.length`, and an entity without data as `entity.no_data`. `panel_render` of a scene panel draws entities, marker anchors, label dots, and threshold or band outlines, but not overlay text or marker rings. `capture_frame` shows the overlay text and marker rings.

## Camera Commands

`camera_get` reads the current orbit and the saved cameras of a scene panel. `camera_set` moves the camera to a saved one or to an orbit that you give. `camera_save` reads the current orbit from the app, writes it into the option `views` and records it in the journal. All three need the app, and `camera_save` fails when no app view gives an orbit. [Camera Commands](../reference/mcp-commands.md#camera-commands) lists the arguments.

## State Commands

`state_create`, `state_patch` and `state_remove` edit the declaration of a variable in the blueprint. `state_set` changes only the current value, and it makes the same `state` event as a control does. `state_get` reads the variables with their writers and readers. A writer or a reader is the place in the blueprint, such as `panel[0].options.select`.

A variable that a reference, a control or a pick uses cannot be removed. The variable `cursor` is read-only. [State Variable Commands](../reference/mcp-commands.md#state-variable-commands) lists the arguments.

## Selection Commands

`selection_set` picks an item in a panel in one of two ways, or it clears the selection. The first way names an entity and the index of its item. The second way names a program and an element of its item map, at the cursor, as [Pieces](pieces.md#selection-and-picking) describes. The command makes the same `pick` event, the same fields and the same state writes as a person's pick, with the origin of the caller. For a surface, the index is `row * columns + column` in the grid of the entity. `selection_get` reads the [pick fields](../builder/scene-entities.md#pick-fields) of the last pick. [Selection Commands](../reference/mcp-commands.md#selection-commands) lists the arguments.

## Control Set

`control_set` sets the number of a slider that is bound to `value` or to a state. It makes the same `control` event as a person's edit, and it answers with the value that the slider holds now. A control that is bound to a parameter, an action, the run or the cursor refuses the call. Those targets have their own tools: `run_set_param`, `run_action`, `run_pause` and `cursor_set`.

## Cursor Commands

`cursor_get` reads the cursor and the steps that each source keeps. A source has a note when the budget shortened it. `cursor_get` also works while no source keeps a step, but the app then refuses a move that holds the cursor.

`cursor_set` moves the cursor to a step, follows the newest step, or plays. A step outside the kept steps goes to the nearest kept step, and the answer gives the step that the cursor took. `cursor_step` moves the cursor over a number of kept steps, forward or back. A held cursor changes `panel_data`: its `data.cursor` states the step or the window, and the version changes. [Step Cursor Commands](../reference/mcp-commands.md#step-cursor-commands) lists the arguments.

## Instrument of a Command

The state, selection, control and cursor commands act on the open blueprint. The session read and change commands (`state.get`, `state.set`, `selection.get`, `selection.set`, `control.set`, `cursor.get`, `cursor.set`, `cursor.step`) accept a saved instrument ID in `instrument`. The `create`, `patch`, and `remove` commands for states and controls do not accept `instrument`. A browser window can show that instrument while Caliper App shows another one. The IDs of panels, controls and states are unique only inside one instrument, thus the events of these commands name their instrument too.

When no window shows the named instrument, the state, control and selection commands change the values that Caliper keeps for it, and the next window that opens it shows them. The cursor is one step for the session. A cursor command with `instrument` uses the kept steps of that instrument, and each window shows the cursor inside its own kept steps. An unknown ID gives `instrument.not_found`.

## Annotation Commands

The annotation is a table with an `id`, a `kind` and the keys of that [kind](../builder/annotations.md#annotation-table). `annotation_set` creates it or replaces the annotation with the same id, and `annotation_remove` removes it. [Annotation Commands](../reference/mcp-commands.md#annotation-commands) lists the arguments.

## Layout Lock

`layout_lock` locks or unlocks the whole layout. While the layout is locked, every panel and control is non-closable, and the tools that add, remove or move a panel or a control fail. The key `closable` of a panel or a control protects a single component even when the layout is unlocked. [Layout Lock](../builder/blueprint-format.md#layout-lock) and [Non-Closable Components](../builder/blueprint-format.md#non-closable-components) describe both keys.

## Events

The tools make the events that [Run Control and Events](run-control-and-events.md#events) describes. A wait with `events_wait` on the kinds `pick`, `select`, `state`, `control`, `cursor` and `blueprint` is the way to know that a change reached the instrument. An agent reads `panel_data` after the event, because the version of the data changes when its inputs change.
