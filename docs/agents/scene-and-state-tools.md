# Scene and State Tools

An agent edits scenes, cameras, state variables, selections, controls, the time cursor, annotations, and layout locks in the open blueprint of Caliper App with the tools on this page and [Caliper MCP](mcp-server.md). The builder pages describe what each key does. This page says what the tools are for and how they behave. [Tools](mcp-server.md#tools) says where to read the arguments, the result and the codes of each tool.

## Tool Kinds

A tool is an edit, a change or a read. An edit changes the open blueprint. It has a dry run, a diff, an undo step, a journal entry and the review of its origin, like `panel.create`. A change moves state of the session, such as a value or the cursor. It has no undo step and no journal entry, and each mode except read only runs it at once. A read changes nothing.

| Tool | Kind | Purpose |
|---|---|---|
| `entity_set`, `entity_remove` | Edit | Add, replace or remove an entity of a scene panel |
| `camera_get`, `camera_set` | Read, change | Read or move the camera of a scene panel |
| `camera_save` | Edit | Save the current camera as a named view |
| `state_create`, `state_patch`, `state_remove` | Edit | Declare, change or remove a state variable |
| `state_set`, `state_get` | Change, read | Set a state value, or read the variables with their writers and readers |
| `selection_set`, `selection_get` | Change, read | Pick an item as a person does, or read the last pick |
| `control_set` | Change | Set the value of a control |
| `cursor_get`, `cursor_set`, `cursor_step` | Read, change | Read or move the time cursor |
| `annotation_set`, `annotation_remove` | Edit | Add, replace or remove an annotation of a panel |
| `layout_lock` | Edit | Lock or unlock the whole layout of the open blueprint |

## Entity Commands

The entity is a table with a `path` and the other keys of an [entity](../builder/scene-entities.md#entity-table). `entity_set` creates the entity or replaces the entity with the same path, and `entity_remove` removes it. Both work only on a scene panel. [Scene Entity Commands](../reference/mcp-commands.md#scene-entity-commands) lists the arguments.

`panel_data` of a scene panel gives the arrays of each entity as slots. The `x` and `y` slots of a surface hold the axes. A wrong shape or length shows as the code `entity.shape` or `entity.length`, and an entity without data as `entity.no_data`. `panel_render` of a scene panel draws the entities and the anchors of markers, but not the texts of annotations. `capture_frame` shows the texts.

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

The state, selection, control and cursor commands act on the open blueprint. Each one accepts the ID of a saved instrument in `instrument` and then acts on that instrument. A browser window can show it while Caliper App shows another one. The IDs of panels, controls and states are unique only inside one instrument, thus the events of these commands name their instrument too.

When no window shows the named instrument, the state, control and selection commands change the values that Caliper keeps for it, and the next window that opens it shows them. The cursor is one step for the session. A cursor command with `instrument` uses the kept steps of that instrument, and each window shows the cursor inside its own kept steps. An unknown ID gives `instrument.not_found`.

## Annotation Commands

The annotation is a table with an `id`, a `kind` and the keys of that [kind](../builder/annotations.md#annotation-table). `annotation_set` creates it or replaces the annotation with the same id, and `annotation_remove` removes it. [Annotation Commands](../reference/mcp-commands.md#annotation-commands) lists the arguments.

## Layout Lock

`layout_lock` locks or unlocks the whole layout. While the layout is locked, every panel and control is non-closable, and the tools that add, remove or move a panel or a control fail. The key `closable` of a panel or a control protects a single component even when the layout is unlocked. [Layout Lock](../builder/blueprint-format.md#layout-lock) and [Non-Closable Components](../builder/blueprint-format.md#non-closable-components) describe both keys.

## Events

The tools make the events that [Run Control and Events](run-control-and-events.md#events) describes. A wait with `events_wait` on the kinds `pick`, `select`, `state`, `control`, `cursor` and `blueprint` is the way to know that a change reached the instrument. An agent reads `panel_data` after the event, because the version of the data changes when its inputs change.
