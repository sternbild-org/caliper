# Blueprint Format 4

This page gives the grammar of blueprint format 4 as the code reads it, and not as the other pages describe it. The source of truth is the reader in `src/core/blueprint/json_form.cpp`, its key lists in `src/core/blueprint/common.cpp` and the validator in `src/core/blueprint/validate*.cpp`. The page also lists each place where a second copy of the grammar disagrees with the reader, and each field that the reader keeps but that no part of the product uses.

## Readers and Writers

One library reads and writes blueprints. `parse_toml` changes the TOML text into a JSON tree, and `from_json` decodes that tree. `from_json_text` and `from_snapshot_text` read the canonical JSON text, and all four reach one decoder, `decode_document`. The writers `to_toml`, `to_json` and `to_json_text` write the canonical forms. The decoder checks the types, the keys, the required keys and the enumerations, and the validator checks the references, the shapes and the ranges.

Caliper Web reads a blueprint through the WebAssembly build of the same library, because the page receives the snapshot text of `page.snapshot` and gives it to the WebAssembly module. The TypeScript code of Caliper Web reads no blueprint key. Caliper Py reads no blueprint, and the Python code of the agent receives blueprint text from `blueprint.get` and sends it back unchanged. Some acceptance drivers and benchmark tools read blueprint files with `tomllib`, but they are tests and tools, not readers of the product.

Three other copies describe parts of the grammar by hand:

- The JSON Schema `caliper-blueprint-v4.schema.json` in `src/core/blueprint/schema`, which Caliper MCP served and which a test checked against the fixtures. The format 5 schema replaced it.
- The argument and result schemas of the edit commands in `src/core/commands/command_table.cpp`, for example the panel of `panel.create`.
- The prose pages of the Builder section, such as [Blueprint Format](../builder/blueprint-format.md) and [Scene Entities](../builder/scene-entities.md).

## Values

A blueprint is a TOML table or a JSON object. A value is a string, a number, a boolean, an array or a table. The reader refuses a TOML date or time, a JSON null, a number that is not finite and an integer above 2^53 - 1. An integer place also takes a number with no fraction, such as `2.0`. A text has at most 524,288 bytes, a document has at most 65,536 values, and tables and arrays nest at most 32 levels.

## Document

The root holds the keys of this table. An unknown key is `blueprint.unknown_key`, except `x`.

| Key | Value | Required |
|---|---|---|
| `caliper_blueprint` | The integer 4 | Yes |
| `instrument` | Table: `title`, `description`, `layout_locked`, `x` | No |
| `source` | Array of source tables, at most 64 | No |
| `panel` | Array of panel tables, at most 64 | No |
| `control` | Array of control tables, at most 64 | No |
| `state` | Array of state tables, at most 64 | No |
| `program` | Array of program tables, at most 16 | No |
| `piece` | Array of inline piece tables | No |
| `provenance` | Table: `foreign`, `from`, `reviewed`, `x` | No |
| `layout` | A layout node | No |
| `stage` | Array of tables, read only to give a warning | No |
| `x` | Extension table | No |

The reader refuses each other version with `blueprint.unsupported_version`. Panels and controls share one set of ids, and an id matches `^[a-z][a-z0-9_-]{0,63}$`.

## Sources

A source table holds `id`, exactly one of `catalog`, `sql` and `from`, the optional `history` and the optional array `transform`. A `catalog` value is `<kind>:<name>`, and the kinds are `table`, `tensor`, `live`, `feed`, `metric` and `run`. `history` is the number of kept steps, from 0 to 65,536, and only a source whose root is a `live` source takes it.

Each transform table has the key `op`, and the other keys depend on the operation:

| `op` | Keys |
|---|---|
| `slice` | `axis` (required), `index`, `start`, `stop`, `step` |
| `reduce` | `axis` (required, an integer or a list), `fn` (required), `keepdims` |
| `normalise` | `axis`, `mode` (required) |
| `window` | `start`, `stop`, `steps` |
| `surface` | `max_cells`, `pool` |
| `path` | `columns`, `max_points` |

The values of `fn` are `mean`, `sum`, `min`, `max`, `std`, `var`, `norm`, `argmax`, `argmin` and `entropy`. The values of `mode` are `minmax`, `zscore`, `softmax` and `l2`, and the values of `pool` are `mean`, `max` and `min`. The keys `index`, `start`, `stop`, `step` and `steps` also take a binding reference.

## Panels

A panel table holds `id`, `primitive`, `title`, `closable`, `bind`, `options`, `entity`, `annotation` and `x`. Only `id` and `primitive` are required. The value of `primitive` selects the slots of `bind` and the keys of `options`:

| `primitive` | Slots of `bind` | Keys of `options` |
|---|---|---|
| `series` | `x`, `y` | `legend`, `select`, `x_label`, `x_log`, `x_range`, `y_label`, `y_log`, `y_range` |
| `heatmap` | `values` | `colormap`, `legend`, `range`, `select`, `x_label`, `y_label` |
| `points` | `color`, `positions`, `size`, `x`, `y`, `z` | `colormap`, `legend`, `scale_bar`, `select`, `x_label`, `y_label`, `z_label` |
| `histogram` | `values` | `bins`, `legend`, `range`, `x_label`, `y_label`, `y_log` |
| `table` | `rows` | `columns` |
| `image` | `values` | `colormap`, `legend`, `range`, `scale_bar`, `select` |
| `text` | `value` | `fields`, `format`, `text` |
| `scene` | `scene` | `axes`, `box`, `exclude`, `include`, `labels`, `legend`, `scale_bar`, `select`, `up`, `view_camera`, `views` |
| `ui` | Any id | `select` |

A slot holds a binding string, a list of binding strings or a binding reference. The validator takes a list only in the slot `y` of a series. The options `range`, `x_range`, `y_range` and `colormap` also take a binding reference. `legend` is `"auto"`, `true` or `false`, and `select` is a table of `state`, `field` and the optional `entity`. A text panel takes either the static `text` or the bound text `format` with its `fields`.

### Scene Options

`view_camera` is the camera that the panel opens on. It is an orbit table of `target`, `distance`, `azimuth` and `elevation`, or the entity path of a camera of the scene. `views` is a list of 1 to 16 saved cameras, and each one holds all of `name`, `target`, `distance`, `azimuth` and `elevation`. `up` is one of `+x`, `-x`, `+y`, `-y`, `+z` and `-z`, and `box` is `"auto"` or three positive numbers. `include` and `exclude` hold 1 to 64 entity path patterns.

### Entities

A scene panel holds at most 64 entity tables in the array `entity`. An entity holds `path`, `draw`, `title`, `bind`, `options`, `pose` and `x`, and `path`, `draw` and `bind` are required. `draw` is `points`, `lines` or `surface`. `bind` is a source id or a table of slots, and the slots and options depend on `draw`:

| `draw` | Slots | Options |
|---|---|---|
| `points` | `positions`, `x`, `y`, `z`, `values`, `colors`, `radii` | `colormap`, `vmin`, `vmax`, `size_px`, `shape`, `x`, `y`, `z`, `own`, `depth_offset`, `highlight`, `visible` |
| `lines` | `positions`, `x`, `y`, `z`, `values`, `colors` | `colormap`, `vmin`, `vmax`, `mode`, `width_px`, `x`, `y`, `z`, `own`, `depth_offset`, `highlight`, `visible` |
| `surface` | `height`, `values`, `x`, `y` | `colormap`, `vmin`, `vmax`, `depth_offset`, `highlight`, `visible` |

A pose table holds `position` (three numbers), `rotation` (four numbers) and `scale` (three numbers).

### Annotations

A panel holds at most 64 annotation tables in the array `annotation`. An annotation holds `id`, `kind`, `axis`, `value`, `range`, `at`, `text`, `fields`, `leader`, `emphasis` and `x`. `kind` is `label`, `threshold`, `band` or `marker`, and `emphasis` is `accent` or `muted`. The keys `text` and `fields` are a bound text.

## Controls

A control table holds `id`, `kind`, `title`, `closable`, `bind`, `options` and `x`, and `id`, `kind` and `bind` are required. `kind` is `slider`, `button` or `transport`. `bind` is `param:<name>`, `action:<name>`, `run:pause`, `value`, `state:<id>` or `cursor`. The options are `min`, `max`, `step`, `log` and `value` for a slider, and `speed` and `keys` for a transport. `min` and `max` also take a binding reference.

## State Variables

A state table holds `id`, `title`, `type`, `default`, `min`, `max`, `choices` and `x`, and `id` and `type` are required. `type` is `number`, `integer`, `boolean`, `text`, `range` or `list`. The id `cursor` is reserved for the time cursor.

## Programs

A program table has one of two forms. The reader selects the instance form when the table holds one of the keys `piece`, `bind` or `panel`.

The one-pass form holds `id`, `title`, `wgsl`, `entry`, `inputs`, `output`, `limits`, `workgroups`, `params` and `x`, and `id`, `wgsl`, `inputs` and `output` are required. An input is a table of `var` and `source`, and `source` is `live:<name>`. `limits` holds `time_ms`, `memory_mb` and `every`, and `workgroups` is three counts. The output has the key `kind`:

| `kind` | Keys |
|---|---|
| `geometry` | `panel` (required), `entity`, `part` (`points` or `lines`), `max_count` (required), `arrays` (required: `positions`, `colors`, `values`, `radii`), `style` (`colormap`, `vmin`, `vmax`) |
| `pixels` | `width`, `height` (both required), `format` (`rgba8unorm`) |
| `tensor` | `shape` (required) |

The instance form holds `id`, `title`, `piece`, `bind`, `panel`, `params` and `x`. A key of the one-pass form in an instance is `program.form_mixed`. `piece` is a pin of `name`, `version`, `hash` and `from`, and `from` is `library` (the default), `workspace` or `inline`. A pin hash is `sha256:` and 64 lowercase hex digits. Each `bind` value is `live:<tensor>` or `program:<id>/<resource>`, and `panel` names a scene panel. In both forms, `params` maps a name to a number or a binding reference.

## Inline Pieces

An inline piece table holds the keys of a `piece.toml` manifest (`name`, `version`, `description`, `inputs`, `params`, `resources`, `imports`, `depends`, `derive`, `draw`, `ui`, `sample` and `hash`) and the table `files` with `common`, `derive`, `draw` and `ui`. [Piece Format](../reference/piece-format.md) gives the manifest. The piece hash covers the canonical manifest and the files, and no key of the blueprint around the piece.

## Provenance

The table `provenance` holds `foreign` (required), `from` and `reviewed`. Each reviewed item is a table of `target` and `sha256`. `target` is `program:<id>`, and `sha256` is 64 lowercase hex digits without a prefix.

## Layout

A layout node is one of four forms:

- A string, which is the id of a panel or a control.
- A leaf table of `panel` and `min`. `panel` names a panel or a control, and `min` is two integers from 4 to 400.
- A split table of `split` (`horizontal` or `vertical`), `children`, `ratio`, `shares`, `title` and `x`. `ratio` is a number from 0.05 to 0.95 and needs two children. `shares` holds one positive number for each child.
- A tabs table of `tabs` and `title`.

A split with both `ratio` and `shares` is `blueprint.bad_layout`. A layout has at most 256 nodes, 64 children in one node and 8 levels.

## Binding References

A binding reference is a table with exactly one of `control`, `selection` and `state`, and the optional `field`, `entity` and `default`. It stands only at the places that the sections above name.

## Extension Tables

The key `x` holds a table that the reader keeps without a check and that the writers write back. The root, `instrument`, a source, a transform, a panel, its options, an entity, an annotation, a control, its options, a state variable, a program, `provenance` and a split or tabs node take it. A leaf table, an output, a pin, a saved camera, an orbit table, a pose and the tables of a piece refuse it.

## Retired Forms in the Reader

The reader still accepts two forms of earlier versions:

- An item of the array `stage` gives the warning `blueprint.stage_replaced`, and the blueprint opens without it. The next save omits the stage.
- A reviewed item whose `target` starts with `stage:` is dropped without a diagnostic.

## Disagreements with the Reader

The JSON Schema disagrees with the reader at these places:

| Place | Reader | JSON Schema |
|---|---|---|
| Option `select` of a series or a ui panel | Accepted | Refused |
| Option `select` of a table panel | Refused | Accepted |
| Array `stage` | A warning | Refused |
| Item of `views` | All five keys required, and the list is not empty | Only `name` required, and an empty list passes |
| Annotation | The keys of its kind required (for example `at` and `text` for a label) | Only `id` and `kind` required |
| Annotation on a table or a text panel | Refused | Accepted |
| Bound text with `fields` only | `blueprint.missing_key` | Accepted |
| `count` of a draw buffer, `fields` of a draw pick | Optional | Required |
| Slider option `step` | Above 0 | At least 0 |
| Entity options `size_px`, `width_px` and `shape` | 0.5 to 64, 0.5 to 32, and `disc` or `square` | Above 0, above 0, and any text |
| Entity `title`, saved camera `name` | 1 to 128 and 1 to 64 characters | 1 to 256 and 1 to 255 characters |
| Saved camera `distance` | Above 0 | At least 0 |
| Draw target `scale`, pass `instances` | 1, 0.5 or 0.25, and 1 to 4,194,304 | 0.25 to 1, and any integer or text |
| State id `cursor` | Refused | Accepted |
| Count of `shares` | Equal to the count of the children | Not checked |

The command table disagrees with the reader at these places:

| Place | Reader | Command Table |
|---|---|---|
| Panel in the result of `panel.patch` | Holds `entity` and `annotation` | The panel schema has neither key and is closed |
| `entity` and `annotation` of `panel.create` and `panel.patch` | At most 64 | At most 256 |
| Option `colormap` | A name or a binding reference | A name |
| Item of the option `views` in `panel.create` | All five keys required | Only `name` required, while the schema of `camera.get` requires all five |
| Entity path of `selection.set` and `entity.remove` | Lowercase `[a-z0-9_-]`, 1 to 8 segments | `[A-Za-z0-9_.-]`, up to 16 segments |
| Example of `entity.set` | `bind` required | The example has no `bind` |

## Fields That No Part of the Product Uses

The reader keeps these keys, the validator checks them and the writers write them back, but no code outside the blueprint library reads them:

- The pose of an entity (`position`, `rotation` and `scale`). The scene of a panel does not move an entity by it.
- The title of an entity.
- The axis of a highlight (`EntityStyle::highlight_along`), which `entity_style` computes from the option `highlight`.
- The transport option `keys`. The command `control.get` returns it, but the key handling of a transport does not read it.
- Each `x` table, except `x.node_editor` of the root, which holds the node positions of the node editor, and the `x` of a transform, which makes the node editor refuse an edit of that source.

## Conversion to Format 5

Format 5 uses the words of the [Glossary](../reference/glossary.md) in each key, and it says each fact in one way. Caliper reads a format 4 document through one conversion to format 5, and the rest of the product knows only format 5. This section gives each change, its reason, the keys that stay and the rules of the conversion.

### Renamed Keys

| Format 4 | Format 5 | Place | Reason |
|---|---|---|---|
| `caliper_blueprint = 4` | `caliper_blueprint = 5` | Root | The keys change, thus an older reader must refuse the document. |
| `primitive` | `kind` | Panel | The Glossary names the value a panel kind. Controls, annotations and program outputs already use the key `kind` for the same fact. |
| `view_camera` | `camera` | Options of a scene panel | The Glossary retires "view" for a viewpoint of a scene and names it a camera. |
| `views` | `cameras` | Options of a scene panel | The saved viewpoints are cameras. The key of each camera (`name`, `target`, `distance`, `azimuth` and `elevation`) stays. |
| `draw` | `part` | Entity | The Glossary names scene geometry a part. A geometry output of a program already uses `part` for the same fact, and `draw` also names the draw program of a piece. |
| `ratio` | `shares` | Split of the layout | Two keys gave the proportion of a split. `shares` also gives the proportion of a split with more than two children, thus it stays. |

The values of each renamed key stay the same. The WGSL names of the view matrix stay, because a change of a WGSL name changes the hash of each piece that uses it.

### Removed Forms

Format 5 has no array `stage` and no reviewed target `stage:`. Pieces replaced stages, and the format 4 reader only gave a warning for them. The conversion keeps that behavior: it removes each stage with the warning `blueprint.stage_replaced`, and it removes each reviewed target that starts with `stage:`.

### Kept Keys

These keys stay in format 5, each one for its reason:

- `source` stays, because no Glossary word replaces it. The Glossary does not say whether a blueprint source is a data view.
- The key `panel` of a layout leaf stays, although a leaf can also name a control. The Glossary has no word for a panel or a control in a layout.
- `sha256` of a reviewed item stays a bare hex digest, while the `hash` of a pin has the prefix `sha256:`. The reviewed item is the argument shape of the command `provenance.approve`, and a change of it is a change of a command.
- The option `text` of a text panel and the bound text `format` with `fields` stay apart. A static text holds at most 16,384 characters on many lines, and a bound text holds at most 1,024 characters.
- The fields that no part of the product uses stay, because a removal deletes data from the files of a person. Each one is a product fault to fix in its reader.
- The tables of an inline piece stay, because the piece hash covers them.

### Conversion Rules

The conversion changes the JSON tree of a format 4 document into the tree of a format 5 document. It reads only the tree, with no clock, file, environment or locale, thus the same document gives the same tree on each machine. The canonical text of a converted document is the text that the format 5 writer gives for that tree.

A split with `ratio` and no `shares` gets two shares in percent: `shares = [100 r, 100 - 100 r]`. The conversion computes the two numbers in decimal arithmetic from the shortest decimal text of `r`, thus `ratio = 0.62` gives `shares = [62.0, 38.0]` and no rounding error. The layout gives the same sizes for both forms, except that a size can differ by one pixel where the two computations round to different sides of a half pixel. The conversion refuses a ratio that format 4 refused: a ratio that is not a number from 0.05 to 0.95, a split with a ratio and other than two children, and a split with both a ratio and shares. It gives `blueprint.bad_layout` for each of them.

When `parse_toml` converts a document, it moves the position of each renamed key to the new key. Thus a diagnostic on `panel[0].kind` names the line of `primitive` in the format 4 text.

### Identity and Hashes

No hash covers the key names of a blueprint, except a digest of the canonical text:

- The hash of a piece covers its manifest and its files, and the pin of a program holds that hash. The conversion changes neither, thus each pin stays valid.
- The review hash of a program covers its WGSL or its piece hash, and its target `program:<id>` does not change.
- A digest of the raw bytes, such as the bundled file list of a demo or the approval digest of an instrument, covers the file on disk. The reader does not change the file, thus the digest stays valid until a save.
- A digest of the canonical text, such as the refresh proof of a demo or the approval digest of a save, covers the format 5 text of the converted document.

### Files on Disk

The reader does not write a file. A format 4 file opens with no unsaved changes, and it stays format 4 on disk until a write that exists for every format, such as Save. That write gives format 5.

### Saved Session State

The session state of a workspace holds blueprint snapshots, the canonical text of the saved file and the arguments of the edit commands in the undo history and in the previews. Session state version 2 holds them in format 5. When the session restores a state of version 1, it converts the snapshots through the reader, gives the saved text again in the canonical text of format 5, and converts the panels and entities in the arguments of `panel.create`, `panel.patch` and `entity.set`.
