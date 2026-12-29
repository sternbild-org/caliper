# Pieces

An agent that uses only Caliper MCP (`caliper-mcp`) can write the graphics of an instrument. The unit of this work is the piece. A piece is a folder with a manifest and WGSL files, and it has two halves. The derive half runs compute passes in the training script and publishes named, typed resources. The draw half runs in the viewer every frame, reads those resources, and draws into a scene panel. A program of the open blueprint is an instance of a piece. It binds the inputs of the piece, sets its parameters, and names its panel.

The sandbox checks both halves before anything runs. Every access of a piece to a buffer stays bounds-checked. A piece never writes a model tensor, and it never adds a message per training step. [GPU Programs](gpu-programs.md) describes the one-pass programs, the sandbox and the shared cadence that the derive half uses. [Piece Format Reference](../reference/piece-format.md) lists the generated manifest schema, resource limits, and check codes.

A piece can add `ui.luau` for interactive panels over Dear ImGui, ImPlot, and a 2-D vector surface through `canvas` ([UI Pieces](../development/piece-interfaces.md)). Scripts in `ui.luau` draw paths, Bezier curves, nested transforms, and hit-tested shapes inside `canvas.begin`, and they submit custom model inputs through `cmd.run("run.eval", ...)`. A panel that needs only class scores sends `reply = "scores"` and reads the one source `live:eval.reply` ([Scores Reply](../development/piece-interfaces.md#scores-reply)). Two such panels of one instrument send two keys and read `live:eval.reply.<key>`, so that neither panel replaces the request of the other ([Requests by Key](../development/piece-interfaces.md#requests-by-key)).

## Piece Folder

A piece is a folder with the manifest `piece.toml`, up to three WGSL files, and an optional `ui.luau` script. The file `common.wgsl` holds structs, constants and functions that both halves include. The file `derive.wgsl` holds the entry points of the derive half, and `draw.wgsl` holds the entry points of the draw half. The file `ui.luau` holds the optional UI script of the piece. The optional folder `sample/` holds one file `sample/<input>.bin` for each input that the manifest names in `sample`. Caliper App reads no other file name.

A workspace piece lives in `<workspace>/pieces/<name>/<version>/`. A name matches `[a-z][a-z0-9_]{0,31}`, and a version is a whole number from 1 to 1,000,000. Thus no path that Caliper App builds can leave the folder `pieces/`. The app refuses a link anywhere in a piece folder, and it opens a file only when its real path lies inside `pieces/`. Each WGSL file holds at most 64 KiB. The samples of one piece hold at most 1 MiB together. A breach gives `piece.bad_path`.

An inline piece lives in one blueprint, in the top-level array `piece`. It has the keys of `piece.toml` plus the `files` table for its WGSL and optional Luau source. A blueprint holds an inline piece for a quick experiment, and `piece.save` moves it into the workspace.

## Piece Manifest

The manifest names the piece, its inputs, its parameters, its resources, its imports and the passes of each half. The files of a piece declare no `@group` and no `@binding`. Caliper writes every binding from the manifest, as the section Generated Header shows.

The Type and Required columns describe the JSON Schema. String lengths count characters. The Required column lists only unconditional requirements. In a nested table, a question mark identifies an optional key. A piece needs at least one of `derive`, `draw` or `ui`.

<!-- BEGIN checked schemas fields piece -->
| Key | Type | Required | Meaning |
|---|---|---|---|
| `name` | `String` | Yes | The name of the piece. See [Piece Folder](#piece-folder) for its format. |
| `version` | `Integer (1 to 1,000,000)` | No | The default version is 1. A saved version never changes. |
| `description` | `String (up to 256)` | No | One line that says what the piece draws or publishes. |
| `inputs` | `Array (up to 8) of piece_input` | No | The typed inputs that a program binds. |
| `params` | `Array (up to 16) of piece_param` | No | The typed parameters with their defaults and ranges. |
| `resources` | `Array (up to 8) of piece_resource` | No | The resources that the derive half writes. |
| `imports` | `Array (up to 8) of String` | No | Shader modules by name and version, such as `colormap@1`. |
| `depends` | `Array (up to 8) of {name, version}` | No | The pieces whose outputs feed the buffer inputs of this piece. |
| `derive` | `piece_derive` | No | The passes and limits of the derive half. A piece that only draws omits this table. |
| `draw` | `piece_draw` | No | The settings and passes of the draw half. A piece that only publishes omits this table. |
| `ui` | `piece_ui` | No | The frame limit of `ui.luau`. A piece without a UI script omits this table. |
| `sample` | `Array (up to 8) of {input, shape}` | No | The inputs that have sample data and the shape of each sample. |
| `hash` | `String` | No | The prefix `sha256:` and 64 lowercase hex digits. The value must match the hash that Caliper computes. |
| `files` | `{common?, derive?, draw?, ui?}` | No | Source text for inline pieces only. The keys `common`, `derive` and `draw` hold WGSL, and `ui` holds Luau. |
<!-- END checked schemas fields piece -->

### Inputs and Parameters

An input of kind `tensor` binds a tensor of the training script. The derive half reads it read-only and in place. An input of kind `buffer` binds a published buffer resource of another program, and the draw half reads it.

<!-- BEGIN checked schemas fields piece_input -->
| Key | Type | Required | Meaning |
|---|---|---|---|
| `name` | `String` | Yes | The WGSL name of the generated array. |
| `kind` | `tensor, buffer` | Yes | Selects a live tensor for the derive half or a published buffer for the draw half. |
| `dtype` | `1 to 5 of f32, i32, u32, u8, u16` | No | The bound tensor must match one of the listed types. The default is `f32`. Separate alternatives with `|` as in `f32|u8`. |
| `rank_min` | `Integer (0 to 8)` | No | The fewest axes of a tensor input. The default is 1. |
| `rank_max` | `Integer (0 to 8)` | No | The most axes of a tensor input. The default is 8. |
| `element` | `f32, i32, u32, vec2<f32>, vec4<f32>, vec2<u32>, vec4<u32>, u8, u16` | No | The element type that the bound buffer must have when it uses a plain type. |
| `struct` | `String` | No | The struct name when the bound buffer uses a struct layout. |
| `fields` | `Array (1 to 16) of String` | No | The fields that the bound buffer must have, in struct order. |
| `title` | `String (1 to 256)` | No | The label of the input in the Builder pane. |
| `optional` | `Boolean` | No | Set to `true` to let a program leave the input unbound. The default is `false`. |
<!-- END checked schemas fields piece_input -->

A tensor input of one 32-bit type binds an array of that type. A tensor input whose dtype names `u8` or `u16`, or several types, is typed by its binding. The header binds the bytes of its tensor in place as `array<u32>` under the name of the input, and it declares two names more. The constant `<name>_type` holds the bound type as `CALIPER_F32`, `CALIPER_I32`, `CALIPER_U32`, `CALIPER_U8` or `CALIPER_U16`. The accessor `<name>_at(i: u32)` returns element `i` of the tensor. It returns `f32` when the dtype names `f32`, else `i32` when it names `i32`, else `u32`. The accessor returns zero at or past the element count of the tensor, which the field `<name>__len` of `shapes` holds. The script composes the header for the bound type, thus the same piece reads a u8 image or an f32 image without a copy. A rebind to a tensor of another type is refused, because the program must compile again. The raw words stay readable within the binding, which holds the bytes of the tensor rounded up to a whole word.

A program may leave an optional input unbound, and the piece then sees a declared default instead of a tensor that it does not need. An unbound tensor input has the shape (0, 0, 0, 0) in `shapes`, and every read of its array gives zero. An unbound buffer input has the count 0 in `counts`, and a pass whose `instances` names it is skipped. A bound tensor never has an axis of 0, because the script imports no tensor without elements. Thus `shapes.<name>.w == 0u` tells a piece that the input is unbound.

A parameter is a field of the generated struct `Params`, and both halves read it as `params.<name>`. A parameter without a value in the program gets a range control from `min` to `max`. Without a range it keeps its default.

<!-- BEGIN checked schemas fields piece_param -->
| Key | Type | Required | Meaning |
|---|---|---|---|
| `name` | `String` | Yes | The name of the field in `Params`. |
| `type` | `f32, i32, u32` | No | The type of the parameter. The default is `f32`. |
| `default` | `Number` | No | The value when the program gives none. The default is 0. |
| `min` | `Number` | No | The lower end of the control range. |
| `max` | `Number` | No | The upper end of the control range. |
| `title` | `String (1 to 256)` | No | The label of the control. |
<!-- END checked schemas fields piece_param -->

### Resources

A resource is a named, typed array that the derive half writes and the viewer reads. A `buffer` holds `count` elements of one plain type or of a struct. A buffer of the narrow element `u8` or `u16` packs four or two elements into each 32-bit word, from the low bits up, and both halves bind it as `array<u32>`. The draw half reads it through the accessor `<id>_at(i: u32)`, which returns zero at or past the valid count in `counts`. A narrow buffer holds at most 134,217,728 `u8` or 67,108,864 `u16` elements, which is 33,554,432 words.

A `texture` has a format and a size for each version. The native derive half writes its texels as a packed `array<u32>` in row order, and it sets the size of the version in `<id>_size`, a `vec2<u32>`. The runtime sets `<id>_size` to the largest sides before each run, thus a piece that never writes it publishes the largest size. A size outside the largest sides, or with more texels than `texels`, gives a version without texels. The viewer checks the format and the size of each version against the manifest, and it makes a texture of that size, which the draw half samples. An `rgba8unorm` or `r8unorm` texture is a `texture_2d<f32>` that the samplers filter.

An `r32uint` texture is a `texture_2d<u32>` that the draw half reads with `textureLoad`. Its optional `fields` declares one pick field, such as `depth: f32` or `class_id: u32`. The field type is `f32`, `i32`, or `u32`. It controls pick decoding and leaves the raw texture bits unchanged. Without a field declaration, the pick field is `value: u32`.

<!-- BEGIN checked schemas fields piece_resource -->
| Key | Type | Required | Meaning |
|---|---|---|---|
| `id` | `String` | Yes | A WGSL name, unique among the inputs, resources and draw buffers of the piece. |
| `kind` | `buffer, texture` | Yes | Selects a buffer of elements or a texture of texels. |
| `element` | `f32, i32, u32, vec2<f32>, vec4<f32>, vec2<u32>, vec4<u32>, u8, u16` | No | The element type of a buffer with a plain or narrow type. |
| `struct` | `String` | No | The struct name for a buffer with a struct layout. |
| `fields` | `Array (1 to 16) of String` | No | List the struct fields in order as `name: type`. An `r32uint` texture can use one field for pick decoding. |
| `count` | `Integer (1 to 134,217,728)` | No | The number of elements in a buffer. A buffer can occupy at most 33,554,432 words. |
| `counted` | `Boolean` | No | Gives the derive half the counter `<id>_count`. The number of valid elements is the smaller of the counter and `count`. |
| `width` | `Integer (1 to 8,192)` | No | The largest width of a texture version in pixels. |
| `height` | `Integer (1 to 8,192)` | No | The largest height of a texture version in pixels. |
| `format` | `rgba8unorm, r8unorm, r32uint` | No | The default is `rgba8unorm`. It uses one word per texel, as does `r32uint`. The format `r8unorm` packs four texels per word. |
| `texels` | `Integer (1 to 67,108,864)` | No | The most texels in a texture version. The default is `width` times `height`. |
| `publish` | `Boolean` | No | Set to `false` to keep a resource private to the script. The default is `true`. |
| `clear` | `Boolean` | No | Set to `true` to set the resource to zero before each run. The default is `false`, and the resource keeps its contents between runs. |
| `keep` | `Integer (1 to 4,096)` | No | The number of versions that step history keeps. The default is 256. |
<!-- END checked schemas fields piece_resource -->

A field type is `f32`, `i32`, `u32`, `vec2<f32>`, `vec4<f32>`, `vec2<u32>` or `vec4<u32>`. The composer follows the WGSL storage rules. An element holds at most 256 bytes, and a struct has at most 16 fields.

A published buffer holds at most 128 MiB because each viewer binds it whole. This limit matches the default WebGPU storage limit. A published texture holds at most 256 MiB, enough for 8,192 by 8,192 RGBA8 or R32 texels.

The published resources of a piece hold at most 512 MiB together under the protocol cap. The total step-history budget is 2 percent of physical RAM with a 768 MiB floor, and `CALIPER_HISTORY_BUDGET` overrides it. The history reserves up to 512 MiB of that budget for published resources. At the 768 MiB floor, sources share at least the other 256 MiB, and one source keeps at most 128 MiB.

The `lines@1` piece holds 4,194,304 segments in separate 32-byte endpoint rows and 8-byte pick rows. The `mesh@1` piece holds 4,194,304 vertices in separate 32-byte vertex rows and 12-byte attribute rows. Its 4,194,304 triangles, 256 MiB texture, and flag word bring the resource maximum to 480 MiB plus 4 bytes. The split retains scalar values, colors, normals, UVs, and pick indices.

A texture with `texels` 67,108,864 holds versions of up to 8,192 pixels per side and 256 MiB. An `r8unorm` texture of 8,192 by 8,192 pixels holds 64 MiB. A private resource holds at most 64 MiB.

## Piece Halves

The two halves share one manifest and the file `common.wgsl`. They run in different processes and at different times.

### Derive Half

The derive half runs at a pass of the shared cadence, inside the budget of the run. The table `derive` holds `passes` (1 to 8), `time_ms` (no default, at most 50), `memory_mb` (64 by default, at most 512) and `every` (1 to 10,000). A stated `time_ms` is the wish of the piece for the GPU time of one run of its passes. When its runs take longer, the derive half runs at a lower rate with the warning `program.slow_pass` and continues to run, as [GPU Programs](gpu-programs.md) describes. A pass has `entry`, a compute entry point of `derive.wgsl` that is never named `main`, `workgroups` (`[1, 1, 1]` when absent) and `writes`, the resources that the pass changes.

The passes run in their order in one submit, with a barrier between two passes. After a run, the runtime publishes each published resource that a pass names in `writes`. A published resource that no pass names is static, and the runtime publishes it after the first run only. A resource keeps its contents from one run to the next, thus the derive half can keep state such as a running mean. A counter returns to zero before each run.

The derive half reads tensors read-only and without a copy. A pass that writes a tensor input is refused. The budget of the shared cadence and any stated `time_ms` apply to one run of all passes. The producer waits until the GPU ends the pass, thus a long pass holds its training step. A hung device stalls the training's own GPU work in the same way, because PyTorch blocks on that work too.

Each derive pass is a program of its entry point alone. It binds only the tensor inputs, resources and counters that its entry point uses, and one pass binds at most 8 storage buffers, the default of WebGPU. A piece can thus hold more storage buffers than one pass, such as a mesh with a texture, when it gives the work to several passes. A pass over 8 gives `program.over_web_limits`, which names the pass.

A compute pass of each half can use `var<workgroup>` for the partial results of one workgroup. The variable starts at zero in each workgroup. A result that another pass reads needs a private resource or a draw buffer.

### Draw Half

The draw half runs in the viewer every frame after the scene draws. The `draw` table configures that work.

<!-- BEGIN checked schemas fields piece_draw -->
| Key | Type | Required | Meaning |
|---|---|---|---|
| `camera` | `orbit, pan_zoom, none` | No | The camera mode of the panel. The default is `orbit`. |
| `buffers` | `Array (up to 4) of {id, element?, struct?, fields?, count, reset?}` | No | The draw buffers keep their contents between frames. Each buffer uses an element type or a struct layout. |
| `targets` | `Array (up to 4) of {id, scale?, clear?}` | No | Offscreen targets with a clear color. The scale of a target is 1, 0.5 or 0.25 of the panel size. |
| `passes` | `Array (1 to 16) of piece_draw_pass` | Yes | Passes of one frame in execution order. |
| `pick` | `{resource, position?, fields}` | No | Maps a picked item to fields of its resource element. The optional `position` names a function with signature `fn(item: u32) -> vec4<f32>`. It returns the three coordinates and a validity flag. |
| `text` | `{anchors, position?, string?, priority?, strings?, strings_from?, align?, hover?, selected?}` | No | Text labels use published anchors and strings from a literal list or a buffer. The optional `hover` table uses a pointer hit, and `selected` uses a draw parameter. |
| `frame_ms` | `Number (0.1 to 16)` | No | The GPU time limit for one frame in milliseconds. See [Draw Budget and Removal](#draw-budget-and-removal) for warnings when this key is absent. |
| `memory_mb` | `Integer (1 to 512)` | No | The viewer budget covers resources, buffer inputs, draw buffers and targets. The default is 64. |
<!-- END checked schemas fields piece_draw -->

A compute pass uses `entry`, `workgroups` and `writes`. A render pass uses `fragment` and can specify `vertex`. The `reads` key names offscreen targets that a pass samples.

<!-- BEGIN checked schemas fields piece_draw_pass -->
| Key | Type | Required | Meaning |
|---|---|---|---|
| `kind` | `compute, render` | Yes | The kind of pass. |
| `entry` | `String` | No | The compute entry point. |
| `workgroups` | `Array (3) of Integer (1 to 65,535)` | No | The workgroup count along each axis of the dispatch. |
| `writes` | `Array (up to 4) of String` | No | The draw buffers that the pass changes. |
| `vertex` | `String` | No | The vertex entry point. If absent, the pass draws the full-screen triangle `caliper_fullscreen` with three vertices. |
| `fragment` | `String` | No | The fragment entry point. |
| `target` | `String` | No | The default is `host`, which gives the color, ID and depth of the panel. Use an offscreen target ID to draw to that target. |
| `reads` | `Array (up to 4) of String` | No | The offscreen targets that the pass samples. |
| `instances` | `integer or string` | No | Give a count or name a published resource or buffer input. Resources use their valid element count or their texel count for textures. The default is 1. |
| `vertices` | `Integer (1 to 65,536)` | No | The vertex count of one instance. This key is necessary when the pass gives `vertex` and omits `indices`. |
| `indices` | `String` | No | A published buffer resource or buffer input of `u32` elements. The pass uses its valid elements as indices, and each instance uses all of them. |
| `topology` | `triangle_list, triangle_strip, line_list, line_strip, point_list` | No | The primitive topology. The default is `triangle_list`. |
| `blend` | `opaque, alpha, additive` | No | The blend mode. The default is `opaque` for `host` and `additive` for an offscreen target. |
| `depth` | `none, test, write` | No | The depth mode. The default is `write` with a vertex entry point and `none` for a full-screen triangle. |
| `pick` | `Boolean` | No | When this key is `true`, the fragment returns `CaliperPicked` and writes the item ID at location 1. Only a pass into `host` can do this. |
<!-- END checked schemas fields piece_draw_pass -->

The passes of one frame run in their declared order. A pass whose `instances` names a resource with no version yet, or with a valid count of zero, is skipped. An offscreen target is `rgba8unorm` at `scale` of the panel size, and it clears to `clear` at the start of each frame. A pass samples a target that an earlier pass of the frame wrote, and never its own target. No pass reads the `host` target. The ID never blends.

A draw buffer keeps its contents from frame to frame, thus motion comes from the draw half. `caliper_view.frame.x` counts the frames since the last reset, and `caliper_view.frame.y` is 1 on the first frame after a reset. The draw runtime zeroes every draw buffer at an install, at a new attachment, and at a new epoch. A buffer with `reset = "cursor"` also returns to zero when the cursor moves by a command, a key or the transport. A buffer with `reset = "resource"` also returns to zero when a resource of the frame changes its version. A change of a parameter never resets a buffer.

An indexed pass has a vertex entry and the topology `triangle_list`, `line_list`, or `point_list`, because a strip would read the index 4,294,967,295 as a restart. Each index becomes the `vertex_index` of the vertex entry. The render graph binds no vertex buffer, thus an index is only a number that the vertex entry reads, and every read of a buffer stays bounds-checked. An index past the valid elements of a resource thus reads zero or an element of the binding, and never memory outside it. The draw runtime checks no index on the CPU, which costs nothing per index. It only holds the index count to the elements of the version, which the buffer holds. A pass whose index resource has no version, or no valid element, is skipped.

The render graph has no custom blend factors, no culling, no storage texture, no multisampling, and no indirect draw or dispatch. A compute pass of the draw half never changes an instance count, because the count comes from the CPU copy of a resource.

## Draw Prelude

The draw runtime puts one fixed WGSL text, the draw prelude, before every pass of a draw half. It is the same in Caliper App and in Caliper Web. It declares these names, which all start with `caliper_` or `Caliper`.

<!-- by hand: The draw bindings appear only in the WGSL source file src/compute/programs/draw_prelude.wgsl. -->
| Group | Binding | Name | Type | Meaning |
|---|---|---|---|---|
| 0 | 0 | `caliper_view` | `CaliperView` | Frame uniform with the matrices `clip_from_world`, `world_from_clip` and `view_from_world`, eye, viewport, pointer, time, step cursor and frame counters. |
| 0 | 1 | `caliper_selection` | `array<CaliperSelected>` | Up to 256 read-only entries with program pick ID, item, flags and the first four integer fields as tensor indices. |
| 0 | 2 | `caliper_linear` | `sampler` | Linear sampler. |
| 0 | 3 | `caliper_nearest` | `sampler` | Nearest sampler. |
| 0 | 4 | `caliper_colormaps` | `texture_2d<f32>` | The Caliper colormaps in one texture. |

`CaliperFullscreen` supplies the input to a full-screen fragment. `CaliperPicked` holds the output of a pass with `pick`.

Inside `caliper_view`, `step` holds the step of the cursor, the newest step, the step of the resources that the frame shows and 1 when the cursor is live. `time` holds the seconds since the install, the seconds since the previous frame and the pixel ratio. `pointer` holds the pointer position in pixels, its buttons and 1 when the pointer is over the panel. A piece reads no state variable by name, thus a piece stays independent of the blueprint that uses it. A parameter carries any value that comes from a state.

### Generated Header

The composer writes the header of each module from the manifest in a fixed order. Thus the app, the script, and Caliper Web bind the same names at the same places. A file that declares `@group` or `@binding` gives `program.binding_not_allowed`.

<!-- by hand: The conditional binding layout for each module half has no shared declaration. -->
| Half | Group | Bindings |
|---|---|---|
| Derive | 0 | 0 `caliper: CaliperFrame`, 1 `params: Params`, 2 `shapes: CaliperShapes` |
| Derive | 1 | One `var<storage, read>` array for each tensor input, at the index of the input |
| Derive | 2 | Each resource at 2 times its index, `read_write`, and its counter `<id>_count: atomic<u32>` or a texture's size `<id>_size: vec2<u32>` at 2 times its index plus 1 |
| Draw | 0 | The five prelude bindings, 5 `params: Params` for a piece with parameters, and 6 for the shared key mask with `pick@2` |
| Draw | 1 | 0 `counts: CaliperCounts`, then each published resource and each buffer input, read-only, from 1 in the order of the manifest |
| Draw | 2 | Each draw buffer at its index, and each declared offscreen target at 4 plus its index |
| Draw | 3 | For `pick@2`, 0 `caliper_pick`, 1 `caliper_pick_polygon` and 2 `caliper_pick_keys` |

`CaliperShapes` holds one `vec4<u32>` for each tensor input, named as the input. It holds the last four axes of the shape, padded with 1 at the front. After them, it holds the element count `<name>__len: u32` of each typed input. `CaliperCounts` holds one `u32` for each published resource and buffer input, which is its valid count in the version of the frame: the elements of a buffer, also of a narrow one, and the texels of a texture. `Params` holds the parameters in the order of the manifest. The composer also writes the struct of each layout in both halves.

A piece may not name a resource, input or draw buffer `params`, `counts`, `shapes` or `caliper`, and it may not declare a name that starts with `caliper_` or `Caliper`. A name with a double underscore is also reserved. A breach gives `program.reserved_name`.

## Shader Imports

A shader module is a WGSL file of helpers that pieces import by name and version. The built-in modules live in `src/compute/programs/library/lib/<name>/<version>.wgsl`. A released version never changes, and a change makes the next version. A module may use the bindings of the prelude, and it declares no binding of its own.

<!-- by hand: The shader modules in src/compute/programs/library/lib/ publish their items only in WGSL source files. -->
| Module | Items |
|---|---|
| `camera@1` | `clip(world), pixel_direction(a, b), offset_pixels(clip, pixels)` |
| `colormap@1` | `VIRIDIS, MAGMA, RDBU, GREYS, sample(map, t), viridis(t), magma(t)` |
| `easing@1` | `smooth(t), out_cubic(t)` |
| `pick@1` | `id(item), selection_count(), selected(item), selected_index(index)` |
| `pick@2` | `id(item), word(i), key(item), secondary_key(item), hovered(key), selected(key), selected_count(), color(color, key)` |

The constants in `colormap@1` select rows of the Caliper colormaps.
In `pick@1`, `id(item)` gives the ID for a pick pass. The other functions read the linked selection.

A piece lists a module in `imports` and calls its items as `<module>::<item>`, for example `colormap::magma(t)`. Caliper resolves the imports before the compiler runs. It checks that each `<module>::<item>` names an imported module and one of its items, and else it gives `piece.unknown_import`. It then rewrites each `::` to `__` and puts the text of the modules, in the order of `imports`, before `common.wgsl`.

The rewrite keeps the length of every line. Thus every line and column of the author files stay where they were. The composed module records its segments, which are the prelude, the generated header, each module, `common.wgsl` and the file of the half. A message of the compiler on a line of the composed text maps back to its file and its line, with the same column. The messages of `piece.check` and the status name that file.

The derive half has no prelude. Modules that read draw bindings, including `colormap@1`, `pick@1`, `pick@2` and `camera@1`, stay out of the derive half. A call of one of them from `common.wgsl` or `derive.wgsl` gives `piece.unknown_import`.

## Hashes and Pins

The hash identifies what runs. It is the SHA-256 of these bytes, in lowercase hex after `sha256:`:

1. The line `caliper-piece/1`.
2. The manifest as RFC 8785 canonical JSON, without `hash` and without the files.
3. For each imported module in the order of `imports`, and then for each of `common.wgsl`, `derive.wgsl`, `draw.wgsl` and `ui.luau` that the piece has, a line `--- <part> <bytes>` and the text with LF line ends.

The hash covers the text of the imported modules, because they run. It does not cover the samples. The canonical JSON and the LF line ends make the hash the same on every platform and in every language that computes it. The editor, the app, and Caliper Web compute it.

A program pins its piece by name, version, hash, and source. The pin is `piece = { name = "...", version = 1, hash = "sha256:...", from = "workspace" }`. `program.create` and `program.patch` write the hash when the pin has none. A pin without a hash in a blueprint file, written by hand or with `blueprint.set_text`, refuses its program with `blueprint.missing_key`, and `program.patch` with the same pin writes the hash. A program keeps its pin until an edit selects another version. Each saved version stays immutable.

When the source of a pin lacks the piece, the state of the program is `refused` with `piece.missing`. When the piece has another hash than the pin, the state is `refused` with `piece.hash_mismatch`. In both cases the blueprint still opens, and the app never pins another version on its own. The person or the agent restores the folder, or pins an existing version with `program.patch`. The app computes the hash from the files that it sends, and it sends a program to the script only when that hash equals the pin. The script checks only the form of the pin hash, because the derive half arrives with imports resolved and without the manifest. Caliper Web computes the hash again from the sections that it receives, and a hash mismatch refuses the program.

### Foreign Blueprints

A blueprint from outside the workspace carries a `provenance` table with `foreign = true`. A program of a foreign blueprint runs only when `provenance.reviewed` holds the hash of its source. For an instance of a piece, the target is `program:<id>` and the hash is the 64 lowercase hex digits of the piece hash. Until a person reviews that hash, the program stays in the `review` state and does not execute its derive, draw, or UI script. The `draw` object of `program.status` also reports `review`.

In Caliper App, a foreign piece in the `review` state displays a Foreign Piece Review Card inside its panel. The card lists the blueprint origin, the piece pin and hash, the active resource limits, and a source preview. When a person clicks the `Approve piece` button, Caliper App writes the target and hash into `provenance.reviewed` as an undoable edit. That approval covers only the exact reviewed hash, and `history.undo` reverts the piece to the `review` state.

No agent, MCP tool, or API caller can approve a foreign piece. Caliper MCP has no tool for `provenance.approve`, and the command layer refuses the command to an agent with `command.not_allowed`. In Caliper Web, `panel.data` withholds the piece source while the piece stays in `review`, and the page shows a read-only review notice. A blueprint from the person's own workspace has no `provenance` table, and its pieces run at once.

## Piece Sources

A program names the source of its piece with `from`.

- `library` is the default. It is the read-only built-in library under `src/compute/programs/library/`. It holds five shader module versions (`camera@1`, `colormap@1`, `easing@1`, `pick@1`, `pick@2`) and 27 library pieces in `src/compute/programs/library/pieces/<name>/<version>/`: 11 scene pieces (`arrows@1`, `boxes@1`, `depth@1`, `frustum@1`, `image@1`, `lines@1`, `mesh@1`, `path@1`, `points@1`, `segmentation@1`, `surface@1`) four interpretability pieces (`attribution_graph@1`, `heat_grid@1`, `logit_bars@1`, `token_strip@1`), `image_grid@1`, eight `panel_*` pieces and three `control_*` pieces. See [Piece Format Reference](../reference/piece-format.md) for the generated schema and limits.
- `workspace` is the folder `<workspace>/pieces/`, which the piece commands write.
- `inline` is the array `piece` of the open blueprint.

The piece `points@1` draws a cloud of round or square points of a size in pixels, or with `radius_mode` 1 of a radius in scene units. It colors them by one color, by a value through a colormap, or by a packed RGBA value. Its derive half reads a tensor of positions with rank 2, a tensor of values and an optional tensor of radii with rank 1, one radius for each point or one for all. The values are an `f32` value or packed RGBA bits for each point, a `u32` packed RGBA, a `u8` color row of 3 or 4 channels, or an `i32`, `u16` or `u8` class id, which takes the class color of the scene, entry k mod 16. Color mode 2 draws the rows, the packed values and the class colors. A radius becomes `radius * radius_scale * (proj_x, proj_y)` in clip units, with a minimum of half a pixel. The param `radius_scale` is the scale of the model-view, and `proj_x` and `proj_y` are the scales of the projection. Saved renderer images and original pick identities check its pixels and picks within the scene test tolerances.

The params `att_ref`, `fade_w0` and `fade_w1` of `points@1` give the depth cues of the live points view, and at 0 they are off. With `att_ref` above 0, a point is its size times clamp(`att_ref` / w, 0.5, 2) wide, where w is its clip-space w. Past `fade_w0`, its color falls linearly toward half at `fade_w1`, and its hue and alpha stay.

The piece `surface@1` draws a height field as a lit surface in a data box.
Its derive half pools a rank-2 tensor into at most `max_cells` cells, as the `surface` operator does.
Its draw half renders this grid, with saved reference images and original pick identities as test expectations.
The params `x_lo` to `z_hi`, `box_x` to `box_z`, `vmin` and `vmax` set the data box and value range.
Each bit of `fit` takes one of these ranges from the data.

The piece `lines@1` reads positions, values, and a topology tensor. It draws segments, strips with their lengths, or edges from index pairs. The piece `arrows@1` reads origins, vectors, and values. Both pieces support one color, colormaps, packed RGBA, width, depth offset, and translucent colors. The piece `path@1` keeps every s-th row of a tensor at the chosen columns and draws a strip through those rows. Each pick returns the original item index.

The pieces `image@1`, `depth@1` and `segmentation@1` draw color images, depth maps and class masks. Their inputs use `u8` or `f32` for images, `u16` or `f32` for depth, and `i32`, `u16` or `u8` for class IDs. Each piece supports up to 8,192 by 8,192 pixels in a texture of at most 256 MiB. The color texture uses `rgba8unorm` with bilinear sampling. Depth and class textures use `r32uint` with exact texel reads. Depth texels contain float bits, and the image map applies its colormap and optional cloud.

Each image lies flat at a pose or on a camera image plane. Without the optional `pose` input, the piece uses the identity pose. The optional segmentation colors cover class IDs from 0 through 65,535. Classes without a color use the default palette. A pick returns the pixel index and its color, depth or class ID.

The piece `boxes@1` draws up to 1,048,576 boxes with optional rotations, colors, labels, and translucent faces. It supports `u8` and `f32` colors, plus `i32`, `u16`, and `u8` class IDs. Its labels contain UTF-8 bytes in 16 `u32` words per row. The piece selects at most 4,096 labels at box centers through its published `names` resource.

The piece `mesh@1` draws up to 4,194,304 vertices and 4,194,304 triangles. It supports normals, flat faces, one color, RGBA, and scalar values through a colormap. Its `faces` resource holds triangle indices. Without indices, each group of three vertices forms a triangle. Without colors, the one color applies. Optional UVs and a texture add bilinear texture samples, multiplied by vertex RGB with texel alpha. The texture supports up to 8,192 pixels per side and 67,108,864 texels.

The piece `frustum@1` draws the frustum of a pinhole camera.
Its derive half reads a pose tensor and a pinhole tensor with seven numbers.
These are fx, fy, cx, cy, image width, image height and image-plane distance.
It draws four edges from the camera center to the image corners and draws the image outline.
The params set one color and a width in pixels.
Each edge returns the camera's pick, element 0.

The library includes four interpretability views over named tensors from `caliper.interp`.
They use `attribution_graph`, `token_strip`, `logit_bars` and `heat_grid`.
The table lists all library pieces with a draw half.

<!-- BEGIN generated schemas draw-library -->
| Piece | Purpose |
|---|---|
| `arrows@1` | Arrows from origins along vectors, a shaft of a width in pixels and a flat head, colored by one color, by a value through a colormap, or by a packed RGBA |
| `attribution_graph@1` | A graph of signed direct effects with deterministic feature positions and node picks |
| `boxes@1` | Boxes from centers, half sizes and rotations, as wire edges of a width in pixels with optional translucent faces, colored by one color, by RGBA or by class id |
| `depth@1` | A depth map through a colormap, nearest, flat at a pose or on a camera's image plane, with its back-projected cloud |
| `frustum@1` | The frustum of a pinhole camera at its pose: four edges from its centre to the corners of its image plane and the outline of the plane, of a width in pixels and one color |
| `heat_grid@1` | A grid of normalized recovery with layer and token position picks |
| `image@1` | A color or grey image, sampled bilinearly, flat at a pose or on the image plane of a camera, with an opacity |
| `image_grid@1` | A paginated grid of 2-D images with optional error filtering, predicted labels, and tile picks |
| `lines@1` | Line segments, strips or index-pair edges of a width in pixels, colored by one color, by a value through a colormap, or by a packed RGBA, at each vertex, strip or edge |
| `logit_bars@1` | Ten output probabilities with baseline ghost bars and token picks |
| `mesh@1` | A triangle mesh from positions and indices, lit by the headlight from its normals or with flat faces, colored by one color, by a value through a colormap or by RGBA, and textured from uvs |
| `path@1` | A path through the rows of a tensor, every s-th row at most max_points of them, as a line strip of a width in pixels colored by the row through a colormap or by one color |
| `points@1` | A cloud of round or square points of a size in pixels or of radii in scene units, colored by one color, by a value through a colormap, or by a packed RGBA |
| `segmentation@1` | A mask of class ids in the colors of its classes, nearest, flat at a pose or on a camera's image plane, at an opacity |
| `surface@1` | A height field of R by C cells as a lit surface in a data box, colored by height or by a value through a colormap, with each cell that has a NaN corner as a hole |
| `token_strip@1` | Eight rows of 25 tokens with activation colors, example picks, and two pages |
<!-- END generated schemas draw-library -->

The scene view draws scene parts and blueprint entities with library pieces.
Current senders supply resources in the [Piece Form](../reference/wire-protocol-3-2.md#piece-form).
A read-only decoder preserves per-shape parts in saved recordings.
The view binds entity poses, depth offsets, class colors, camera intrinsics and panel data boxes to the pieces.
A surface entity uses `surface@1`, and a lines entity with a `path` source step uses `path@1`.

A pinhole view draws pieces within the image rectangle and preserves the letterbox.
Selection highlights use pieces too.
`image@1` dims the picture, and extra `points@1` or `boxes@1` instances draw selected rows without depth.
The view reports unsupported parts and piece errors through its notes.

The live points view uses `points@1` in the app and Caliper Web.
Each instance holds at most 4,194,304 points, with selection instances after the base points.
The view supplies positions, packed colors, camera matrices, point sizes, and depth-cue params.
Private GPU payloads pass through textures and asynchronous readback before the view draws them.
Hover, picks, and selections use CPU-visible positions with the same camera.
The view's own points have no agent draw budget.
The Canvas 2D points view of Caliper JS stays available without WebGPU.

A workspace piece with the name of a library piece replaces it only in a program that says `from = "workspace"`. `caliper-mcp` serves each file of the library as a read-only resource under `caliper://library/`. Thus an agent can read a piece before it pins, copies or imitates it.

## Program Instances

A program of a blueprint is an instance of a piece. It holds no WGSL, and none of the one-pass keys `wgsl`, `entry`, `inputs`, `output`, `limits` and `workgroups`. A mix of the two forms gives `program.form_mixed`.

<!-- BEGIN checked schemas fields program_instance -->
| Key | Type | Required | Meaning |
|---|---|---|---|
| `id` | `String (up to 55)` | Yes | The program ID. |
| `title` | `String (1 to 256)` | No | The label of the program. |
| `piece` | `{name, version?, hash?, from?}` | Yes | The pin identifies the name, version, hash and source of the piece. |
| `bind` | `Object` | No | Give one entry for each required input. Use `live:<tensor>` for a tensor input and `program:<id>/<resource>` for a buffer input. |
| `panel` | `String` | No | The `scene` or `ui` panel that the piece targets. This key is necessary when the piece declares `[draw]` or `[ui]`. |
| `params` | `params` | No | A parameter can take a number or a reference to a control, a selection or a state. |
| `x` | `extension` | No | Extensions. |
<!-- END checked schemas fields program_instance -->

The editor checks each binding against the catalog. It checks the dtype and rank of a tensor, and the layout of the published resource of another program. An input that is unbound and not optional, or an input bound to another dtype, rank or layout, gives `piece.bad_binding`. Buffer inputs that form a cycle give `piece.cycle`. A binding that names a resource that the other piece does not publish also gives `piece.bad_binding`.

A buffer input makes the programs of a blueprint a graph. Only the draw half reads a buffer input. The viewer gives it the version of the other resource at the cursor.

This example is the piece `confusion_grid` of `tests/acceptance/programmable_graphics/pieces/`. It draws a 10x10 row-normalized MNIST confusion matrix with one cell for each true and predicted digit pair. Its derive half computes the matrix from live probe logits and labels. It also places one label anchor for each true-digit row along the left margin. Its draw half has one full-screen pass, and its text table holds the ten row labels.

```toml
--8<-- "tests/acceptance/programmable_graphics/pieces/confusion_grid/piece.toml"
```

A program then places the piece in the panel `matrix`, and it follows the digit that a pick selects through a state variable and selection reference.

<!-- fragment: Supply the blueprint, matrix panel, referenced sources and state, and the actual hash of the workspace piece. -->
```toml
[[program]]
id = "confusion_view"
piece = { name = "confusion_grid", version = 1, from = "workspace", hash = "sha256:..." }
panel = "matrix"
bind = { logits = "live:probe.logits", targets = "live:probe.labels" }
params = { digit = { state = "digit" }, picked = { selection = "digits", field = "digit", default = 0 }, gain = 1.0 }
```

## UI Pieces and Live Interaction

### UI Piece Panels

A piece can add `ui.luau` and a `[ui]` manifest table to draw custom controls, charts, and overlays on a `primitive = "ui"` panel. Use a UI piece when declarative panels and controls cannot express a custom layout, readout, or pointer tool. A `ui` panel accepts at most one `[ui]` program plus up to 16 `[draw]` programs, or one hybrid piece with both halves. `piece.check` runs the strict Luau checker on `ui.luau`, and [UI Pieces](../development/piece-interfaces.md) lists every module signature, option key, and record type. [Instrument Design](instrument-design.md) covers visual choices, continuous gestures, linked updates, and the UI lint rules of `piece.check`.

### State Writes

Choose the [state scope](../builder/state-and-references.md#state-scopes) before you write the piece. Use `session` for a shared change, `window` for a view of stored data and `question` for a new evaluation for one person.

The two arguments of `state.set(id, value)` use the scope of the destination. To state your intent, add a third argument. For a selection with window scope, use `state.set("selected_digit", index, "window")`. A write with `"session"` in that position conflicts with the declaration.

Open the instrument and run `piece.check`. If the instrument declares any scopes, the check treats each omitted scope as `session`. For a conflict, it reports `piece.bad_binding` at the call in `ui.luau`. Correct the write or give the two uses separate states.

The check needs a direct call with a literal state ID and a literal scope. It cannot compare a computed ID, a call through an alias or a standalone piece without the declaration. The third argument has no effect at run time.

### Continuous Frame Interaction

Controls inside `ui.luau` drive GPU views and step history without review cards or undo entries. Call `state.set(id, value)` to update a blueprint state variable bound to WGSL `params`. In a live panel, the runtime applies the write with the complete frame. Bound views can read the new value on their next eligible draw. See [Continuous Channel](../development/piece-interfaces.md#continuous-channel).

Set `history` on `[[source]]` and `keep` on `[[resources]]` to retain step snapshots for cursor scrub. Call `cursor.get()` to read the history bounds. Call `cursor.set(target)` or `cursor.step(delta)` to scrub, and call `cursor.follow()` to resume live mode. Use `cmd.run(name, args?)` for run changes such as `run.pause` or `run.set_param` that require `CommandQueue` and review gates.

### Embedded GPU Views in UI Panels

A `ui.luau` script embeds GPU scene viewports inside a `ui` panel with `scene.begin(id, w, h, opts?)` and `scene.finish()`. Inside the viewport, `scene.points(id, opts)` renders point clouds through `points@1`, and `scene.lines(id, opts)` renders segments or strips through `lines@1`. A `ui` panel also renders `[draw]` programs that target `panel = "<ui_panel_id>"`, filtered by `opts.program` when set. Pass `opts.panel` to borrow a scene panel outside `[layout]`, or pass `opts.live_scene` for a live scene. Both `opts.panel` and `opts.live_scene` require a live Caliper App window and render placeholders in Caliper Web and single-panel `panel.render`. In Caliper Web, embedded `[draw]` shaders use the new cursor after the page accepts the piece frame.

By default, a viewport uses a 2-D `pan_zoom` camera with Cartesian `y_down = false`, and `opts.camera = "orbit"` enables 3-D orbit. Set `opts.interactive = false` during a handle drag, and the camera stays fixed while `SceneInput` still reports pointer motion. `SceneInput.x`, `SceneInput.y`, `scene.world_to_pixels`, `scene.pixels_to_world`, and `scene.draw_*` all use viewport-local logical pixels (`0..w`, `0..h`) above the GPU texture. When a GPU click resolves, `inp.pick` from `scene.finish()` delivers one frame of `PickData` with `entity`, `program`, zero-based `index`, `fields`, and coordinates. While the pointer stays over the viewport, 30 Hz GPU queries update `inp.hover_pick` and clear it to `nil` on miss or exit.

### Script Tensor Bridges and Step Trajectories

When a script holds raw tensors (`live:<name>`), prefer small one-pass `tensor` programs ([GPU Programs](gpu-programs.md)) plus `StepHistory` and `ui.luau` over multi-pass custom shaders. One `[[program]]` with `output = { kind = "tensor", shape = [...] }` publishes `live:program.<id>` into the catalog, and a `[[source]]` with `history` stores step snapshots once. Do not duplicate step history inside custom WGSL ring buffers, and do not pack large projection matrices into the 16 scalar `params` slots.

Keep the total for all `sources.tensor(slot)` calls within `1,048,576` values per frame (`kTensorValuesMax`). For a multi-item image bank `[N, H, W]`, publish `live:program.<id>` and slice one item in a `[[source]]` with `op = "slice"`, `axis = 0`, and `index = { state = "<id>" }`. When `inp.pick` resolves on click, call `state.set("<id>", inp.pick.index)` to select the image. The next eligible image draw can use the new index, even while the run is paused. To read one item's trajectory across kept training steps without extra GPU memory, chain `op = "window"` (`steps = ...`) before `op = "slice"` (`axis = 1`, `index = { state = "<id>" }`) on the `history` source (`window` must precede reference-bound `slice` steps).

Inside `ui.luau`, maintain any high-dimensional orthonormal projection basis directly in Luau tables. When the user drags an axis handle, offset that axis row in 2-D, place the dragged row first, orthonormalize all rows with Gram-Schmidt, and restore row order. Project the current step into `scene.points` (`points@1`), project the selected item's path into `scene.lines` (`lines@1`), and draw axis handles with `scene.world_to_pixels` and `scene.draw_*` (`interactive = false` during drags). Scrub steps with `cursor.set(target)`, `cursor.step(delta)`, and `cursor.follow()`, then check `panel_data` and `capture_frame` to confirm zero errors.

## Piece Commands

Each command maps to one Caliper MCP tool, with the first dot of its name replaced by `_`. The commands `piece.check`, `piece.list`, `piece.show`, and `program.read` read. The commands `piece.save`, `piece.copy`, `piece.update`, and `piece.remove` change the workspace or the open blueprint.

The commands `piece.list` and `piece.remove` return [job IDs](run-control-and-events.md#command-jobs). Read the job events for their results.

[Piece Library Commands](../reference/mcp-commands.md#piece-library-commands) and [GPU Program Commands](../reference/mcp-commands.md#gpu-program-commands) list the arguments, and [Tools](mcp-server.md#tools) says where to read the results. An agent finds a piece with `piece.list`, reads it with `piece.show` and checks a draft with `piece.check`. `piece.copy` makes an own version of a library piece, `piece.save` moves an inline piece into the workspace, and `piece.update` writes a new version.

`piece.check` composes each pass with the prelude and the generated header, and it compiles it as the script and the viewer compile it. The messages of the compiler name the file and the line in that file. `piece.update` and `piece.save` run the same checks first.

Each workspace row in `piece.list` says which saved instruments and which programs of the open blueprint use the version.
If Caliper cannot read an instrument, `piece.list` keeps the readable rows and returns a `usage_warning`.
The `instruments` arrays then contain only the known pins. Remove refuses until Caliper can check all saved instruments.
Undo and Redo also protect the workspace versions they can restore.

The `pinned_by` array lists program IDs in the open blueprint. After a pin edit, save the instrument to update its entry in `instruments`.

For example, open a copy of Class Separation and request `mnist_class_axes` version 9 with `piece.show`.
Edit the returned piece, omit its hash and version, and send it to `piece.update` with `base_version` set to 8.
The command checks the new piece and its program bindings before it writes the version.
All matching programs in the open copy take the new version and hash in one undo step.
Undo restores their previous pins. The new version stays in the workspace.

`piece.save`, and `piece.update` with a `base_version` that a program pins, change the open blueprint. When an agent sends one, the [mode and the rules](http-api.md#command-origin) decide on it as they decide on each other blueprint edit. In Ask mode, the card shows the new pins and the changed files of the piece, and Caliper writes the version only after your approval. If the open blueprint or the saved versions change that edit while the card waits, the command gives `history.conflict` and writes nothing. A `piece.update` that moves no pin needs no card, thus an agent writes its drafts without `base_version` and moves the pin once.

`piece.remove` is destructive. When an agent sends it, it asks for the card of the person unless a [mode or a rule](http-api.md#command-origin) permits it. A pin in the open blueprint, a saved instrument, or undo history gives `piece.in_use`. The refusal names the saved instruments that pin the version. A library piece gives `piece.read_only`. `piece.save` and `piece.update` on a version that exists give `piece.exists`. A command that names a piece that the source lacks gives `piece.not_found`.

`program.create`, `program.patch` and `program.remove` also work on the instance of a piece. `program.create` can add a whole piece to the inline pieces of the blueprint in the same undo step.

`program.read` reads the elements of a published resource from the step history, at the cursor step unless the call names a step. It lets an agent check what a derive half wrote. Each element is the list of the numbers of its fields in order. A vector field gives one number for each component.

## Program Status and Events

`program.status` gives an instance the kind `piece` and its pin. The derive half reports as for any program. An instance that draws also has a `draw` object with the state, the frame time, the memory and the last error of the draw half in the viewer. `draws` is the number of draw records that the last encode call of the draw half gave. `instances` is the sum of their instance counts. Both are 0 when that call drew nothing. Both `error.where` and `warning.where` name the pass, such as `draw.passes[1]`.

The event `program` carries the keys `half` (`derive` or `draw`) and `pass`, the index of the pass or null. The event of a pin that does not resolve has neither key. An agent waits for the event `compiled` of both halves of an instance before it reads. The changes `warned`, `stopped` and `refused` carry the codes of this page. The event `pick` carries the keys of [Selection and Picking](#selection-and-picking). [Run Control and Events](run-control-and-events.md) lists all events.

## Resources and Step History

The script sends each version of a published resource to a viewer as one RESOURCE message. The message needs the capability `resources` on both ends. A script that does not announce it refuses an instance with `program.resources_unavailable`. One message carries one resource, thus a small resource never waits for a large one. A version of more than 8 MiB goes as RESOURCE parts of 8 MiB, which the viewer puts together and shows only whole ([Caliper Net 3.2](../reference/wire-protocol-3-2.md#resource-parts)).

The script sends the frames of a pass to a viewer in chunks of at most 8 MiB and 64 KiB, which is half of the 16 MiB control queue of a connection. A chunk goes only when the viewer's queue then holds at most that much. This count also holds the frames that other programs gave to that viewer in the same pass and that the script has not queued yet. The first chunk goes with the pass or not at all, thus a viewer that falls behind skips whole passes and gets a later pass when it catches up. The other chunks of a pass wait for the viewer, and each step sends the chunks that then fit. A viewer takes no other pass until they went, and a pass makes no copy of its resources while every viewer waits. Two programs that publish 8 MiB each do not fit in one pass of a viewer. The program that the viewer skipped goes first at the next pass, thus the programs reach the viewer in turn. The time of the copies and of the chunks counts toward the overhead of the passes, thus the cadence stretches for a piece that publishes large versions. A pass that would send more than 128 MiB of one buffer, 256 MiB of one texture, or 512 MiB together, from a manifest that did not pass the app's check, stops the program with `program.resource_too_large`.

The app keeps the versions of each published resource in the step history under `<program>/<resource>`, beside the kept steps of the sources. A resource keeps at most `keep` versions. When its ring is full, the history drops every second kept version. From then on it keeps a version only when its step lies far enough after the newest one. Thus the kept versions span the whole run evenly, and the step cursor scrubs the whole training. The viewer gives the draw half the newest kept version at or before the cursor. A version that replaces another at the same step, as after a fork from that step, takes its place in the history, in the draw and in picks and labels.

The app keeps only a version that the pinned piece declares. The program must be in the open blueprint, the piece must publish a resource of that name, and the version must have the declared stride, at most the declared count and count times stride bytes. A texture version must have the declared width and height. The app refuses every other version and keeps nothing of it.

<!-- BEGIN generated schemas history -->
| Limit | Value |
|---|---|
| Source history | 0 to 65,536 steps |
| Default live depth | 64 steps |
| All runs | 2 percent of physical RAM, at least 768 MiB |
| Budget override | CALIPER_HISTORY_BUDGET |
| One source | 128 MiB |
| All published resources | 512 MiB |
| Programs per blueprint | 16 |
| Resources per program | 8 |
| Resources per run | 128 |
| One buffer version | 128 MiB |
| One texture version | 256 MiB |
<!-- END generated schemas history -->

Over the bytes of all resources, the largest rings drop every second version first. Then the largest rings drop their oldest versions, down to one version each. A version that does not fit beside one version of each other resource is not kept. The history can keep two versions of a texture of 256 MiB alone. Other resources share the same budget. Of a piece that publishes 512 MiB at each pass, it keeps one version of each resource, the newest, and the cursor finds no older pass of that piece.

The blueprint saves the pins, the bindings, the params and the inline pieces, and it never saves a resource. When an instrument opens, the app resolves each pin, checks each piece and sends each program to the attached script. The script publishes again from its next pass. Without an attached run, the state of the program is `waiting`.

## Selection and Picking

A pass with `pick = true` writes `pick::id(item)` at location 1 of the `host` target in every frame. The ID holds the pick ID of the program and the item. The pick ID of a program starts above the IDs of the entities of the scene. The scene view reads a 16 by 16 window around the pointer from the newest completed frame, with its ID and depth. A hit of a built-in entity wins only when its depth is nearer.

The item is the index of an element of the resource that the item map names. The item map lists 1 to 8 fields of that element, and each field is an `f32`, `i32` or `u32` field. The item map of a texture names its one field: `rgba` for an `rgba8unorm` texel or the declared scalar field for an `r32uint` texel, or `value` when absent. Its item is a texel of the version in row order. An `r8unorm` texture and a narrow buffer have no item map. The viewer reads the element from the CPU copy of the version that the frame showed. It then makes a `pick` event with these keys beside the common ones.

<!-- by hand: The program pick payload and its item map conversion have no shared declaration. -->
| Key | Value |
|---|---|
| `program` | The id of the program |
| `item` | The element index |
| `step` | The step of the resource version that the frame showed |
| `fields` | The fields of the item map for this element, by name, as numbers |
| `index` | The first four integer fields as tensor indices, and -1 where there are fewer |

A pick in a panel with the option `select` writes a state variable from a field. The field names of a piece are those of its item map. Every draw half of the blueprint also reads the pick through `caliper_selection`. Thus `pick::selected(item)` and `pick::selected_index(index)` let one program mark the head that a pick in another program chose.

`selection.set` makes the same pick without a pointer. It picks one element of the item map of a program at the cursor. The program must draw a piece with an item map in that panel. The result gives the pick fields, and the command makes the same event, state writes and linked selection as a click. The command changes the session and not the blueprint, thus it has no undo step.

[Selection Commands](../reference/mcp-commands.md#selection-commands) lists the arguments. The command fails when the piece has no item map, when the program has no version at the cursor yet, or when the item lies beyond the valid count.

## Program Text

The viewer owns text. A piece publishes the anchors of its labels in a buffer resource, and its text table names them. The table has `anchors`, the resource, and `position`, a `vec4<f32>` field whose xyz is the world position of the label. It has `string`, a `u32` field that indexes `strings`, and an optional `priority`, an `f32` field. The list `strings` holds at most 4,096 strings of at most 64 bytes each.

The strings can also come from the run. With `strings_from`, the table names a published buffer resource or buffer input in place of `strings`, and each of its valid elements is one string. The layout of that buffer holds only `u32`, `vec2<u32>` and `vec4<u32>` fields, at most 64 bytes, and a resource of it holds at most 8,224 elements. The bytes of an element are UTF-8 text, and the first zero byte ends the string before the end of the element. The viewer reads the version of that buffer that the frame shows, and it checks each string again. A string that is not valid UTF-8 leaves its labels out. A literal table holds up to 4,096 strings of at most 64 bytes each. A buffer table can exceed 256 KiB. A derive half writes the strings of a run, such as the label of each box, from a tensor of packed bytes.

The key `align` says where the viewer puts each label. With `placed`, the default, the placer chooses one of eight places around the anchor, as for the other labels of the panel. With `left`, `right`, or `center`, the viewer pins each label at its anchor. The start, end, or middle of the text sits on the anchor, and the text centers vertically. A pinned label does not move away from a label that it overlaps, and the labels that the placer places after it keep clear of it. Axis labels use it.

The scene view reads the anchors of the version that the frame shows and projects them with the camera. It places at most 512 labels with the overlap rule and the leader lines of the other labels of the panel. A label of a higher priority wins an overlap. When more than 512 anchors are valid, the anchors of the highest priority stay. The viewer skips an anchor with a nonfinite position and replaces a nonfinite priority with zero. A string index outside the table leaves it out too. The anchors come from a derive half only, because only the derive half output reaches the CPU. A table that breaks its limits gives `program.bad_text`.

### Hover Labels

The optional `text.hover` table maps a local pointer hit to one label.
For example, `hover = { anchor = 33, string_offset = 32 }` uses anchor 33 and string `32 + item`.
The anchor retains its published position, priority, and alignment.
The viewer hides this anchor when the pointer has no current hit in that program.
The anchor's stored string index does not control a hover label.

The `anchor` field is required, and `string_offset` defaults to zero.
The anchor must fit its resource and have an index below 512.
A hover label requires a buffer item map.
The string offset plus the declared item count must fit the string table.
Strings can come from the manifest or a published resource with a declared count.
A buffer input has no declared count and cannot supply hover strings.

The app and Caliper Web use the program ID target for the local hit.
Pointer exit, camera motion, a drag, or a node resource change clears the previous hit.
The text resources and item map must show the same step.
The hover does not write selection state, send a command, or request a derive pass.
All existing string and label limits apply, and a piece without `text.hover` retains its text behavior.

### Selected Labels

The optional `text.selected` table selects one label from the current draw parameter.
For example, `selected = { anchor = 32, param = "selected_node", string_offset = 32 }` uses string `32 + selected_node`.
The app and Caliper Web use the same parameter bytes as the draw frame.
A selection change needs no new derive pass, resource version, or model step.
The anchor retains its published position, priority, and alignment.
Its stored string index does not control the selected label.

The `anchor` and `param` fields are required, and `string_offset` defaults to zero.
The parameter must have type `i32` or `u32` and name an item in the shown buffer item map.
A negative value, an absent item, or an invalid string hides the label.
The anchor, item map, and text resource must show the same step.
The selected anchor must differ from the hover anchor.
The anchor and string limits for hover labels also apply to selected labels.

## Camera

The viewer owns the camera. A piece selects `orbit` for the 3-D orbit camera of the panel, `pan_zoom` for its 2-D camera, or `none`. The camera `none` gives identity matrices, for a piece that draws in clip space. The programs of one panel must agree. The first program of the panel sets the camera. `program.create` and `program.patch` refuse a program that selects another one with `program.camera_conflict`, and `blueprint.validate` names each later program of a blueprint that holds such a panel. The viewer also refuses the later program with the same code. The saved views of the panel and the commands `camera.get`, `camera.set` and `camera.save` work as they do for entities. A panel that holds programs alone frames their box, -1 to 1 on each axis, and opens at its `view_camera`: the angles of an orbit with the fit of the box at those angles, and its target and distance when it gives them.

## Draw Budget and Removal

A draw half writes only the color, ID and depth of its panel and its own targets. The draw runtime records the passes of each program in its own submit after the frame of the scene. The GPU time of that submit is the frame time of the program. Where the backend has no timestamps, the draw runtime measures the time from the submit until the work finishes, which is an upper bound.

A training run on the same GPU can delay a correct frame by a second or more. A frame that is not done 1 s after its submit is late, and the program submits no new frame until it is done. A late frame draws late, and the draw runtime does not discard it. While a program of a view is late, the view keeps its last picture. When the frame is done, the view draws its whole picture again. A view whose target has no picture yet, for example after a resize, draws what it can and draws the late program when its frame is done.

The source of the piece selects the time rules of its draw. The pin names the source with `from`, as [Piece Sources](#piece-sources) describes. A `PROGRAM` frame whose pin has no `from` gets the rules of a workspace piece. A frame over 250 ms of GPU time is heavy, which is more than 15 times the largest `frame_ms`. Each source has these rules:

- A library piece gets no time-based stop of its draw. Heavy frames, late frames in a row and a frame that stays pending do not stop it. It stays `running`, and it is late while a frame is late.
- A workspace piece or an inline piece gets a warning first. When heavy frames in a row pass 1 s of GPU time together, it gets the recoverable warning `program.draw_over_time`, and it stays `running`. Where the backend has no timestamps, three late frames in a row give the same warning. Only a frame that is not done 30 s after its submit stops it with `program.draw_timeout`.
- For every piece, a late frame that the driver ended stops the program with `program.draw_timeout`. This stop is the failure report of the platform, for example `MTLCommandBufferErrorTimeout` on Metal, and not a time rule of Caliper. Apple documents no duration for it.

The 30 s is a hang guard and not a frame budget. It comes from the GPU watchdog of Chromium, the constant `kGpuWatchdogTimeout` in `gpu/ipc/common/gpu_watchdog_timeout.h`. Its base value is 30 s on Windows, 25 s on macOS and 15 s on other platforms. After this time, Chromium treats a GPU thread without progress as hung. The guard uses the largest of these values.

The draw runtime cannot stop a pass that runs on the GPU. A draw that goes over its frame budget records a warning in status and events while it keeps drawing. The warning clears when the frame time returns within the limit. A draw that the driver ended, a hung draw of a workspace or inline piece and a draw that passes its memory budget stop and release their objects. Other programs of the panel keep drawing, and the derive half keeps its own limits.

<!-- by hand: See Draw::frame_ms in src/compute/programs/piece.h and the warning check in src/runtime/draw/draw_runtime.cpp. -->
| Condition | Result |
|---|---|
| A program omits `frame_ms` and the median GPU time of its last three frames exceeds the measured interval between panel frames | `program.draw_over_time` warning |
| A program is over `frame_ms` on 30 frames in a row | `program.draw_over_time` warning, naming the costliest pass |
| A frame is not done 1 s after its submit | The frame is late. The view keeps its last picture, and the program submits no new frame until the late frame is done |
| Heavy frames in a row of a workspace or inline piece took more than 1 s of GPU time together | `program.draw_over_time` warning |
| Three frames in a row of a workspace or inline piece are late, on a backend without timestamps | `program.draw_over_time` warning |
| A frame of a workspace or inline piece is not done after 30 s | `program.draw_timeout`, at once |
| The driver ended a late frame | `program.draw_timeout` |
| The programs of one panel together are over 16.7 ms on 30 frames in a row | `program.draw_over_time` warning for the costliest program |
| A resource, a draw buffer or a target would pass `memory_mb` | `program.draw_over_memory` |
| The graphics layer refuses a submitted frame | `program.layer_refused` |
| A version is larger than its declared resource, or does not match its layout and count | `program.resource_too_large` or `program.bad_resource` |

The `draw` object of the status stays `running` with `warning` set for a frame-budget warning. It shows `stopped` with `error` set for a timeout, refusal or memory breach. Both objects include the code and the `where` of the pass, such as `draw.passes[2]`. For example, a warning message reads "digit_ring: draw pass 2 (bloom) took 50.0 ms a frame, above its 4 ms". A stopped program frees its buffers and targets. A change of the program installs it again.

## Refusals

A refusal gives a stable code. The table gives examples for pieces and their instances. [Refusal Codes](../reference/refusal-codes.md) lists all codes. The code `program.compile_failed` and the other codes of GPU programs keep their meaning for both halves.

<!-- BEGIN checked registry cases src/compute/programs/pieces.h -->
| Code | Example |
|---|---|
| `piece.bad_binding` | An input that is unbound and not optional, or bound to another dtype, rank or layout |
| `piece.bad_manifest` | A key, a count or a value of the manifest |
| `piece.bad_name` | A name or a version outside its form |
| `piece.bad_path` | A file outside its folder, a link, or a file name that a piece cannot have |
| `piece.cycle` | A piece depends on itself, or a program binds a resource of its own |
| `piece.exists` | That name and version exist in the workspace |
| `piece.hash_mismatch` | A pinned or given hash differs from the hash of the piece |
| `piece.in_use` | The open blueprint, a saved instrument, or undo history needs that workspace version |
| `piece.missing` | A program pins a piece that its source lacks |
| `piece.not_found` | A command names a piece that its source lacks |
| `piece.read_only` | `piece.remove` names a piece outside the workspace |
| `piece.unknown_import` | No such shader module, or `<module>::<item>` names nothing |
| `program.bad_layout` | A field name or type, or a stride above the limit |
| `program.bad_pass` | The kind, entry, target or values of a pass |
| `program.bad_pick` | The item map names no field, or the piece has no pass with `pick` |
| `program.bad_resource` | A resource has an invalid kind or count, or a duplicate ID. A buffer, a texture or the total size of published resources exceeds its limit. |
| `program.bad_text` | The anchors lack fields, the strings exceed a limit, or the buffer layout is invalid. A nonempty `strings` table accompanies `strings_from`, or its published resource exceeds the element limit. |
| `program.binding_not_allowed` | A file declares a binding, or a pass writes a tensor input |
| `program.browser_refused` | WebGPU refused a module or pipeline in Caliper Web |
| `program.camera_conflict` | Two programs of a panel select two cameras. The editor, `blueprint.validate` and the viewer give it. |
| `program.draw_over_memory` | The buffers of a draw exceed its `draw.memory_mb` budget. |
| `program.draw_over_time` | The draw repeatedly takes more time than `draw.frame_ms` allows. |
| `program.draw_timeout` | The GPU driver stops a draw that takes too long. |
| `program.entry_stage` | The shader lacks the entry point or declares it for a different stage. |
| `program.form_mixed` | A program has keys of the one-pass form and a pin |
| `program.interface_mismatch` | A fragment entry reads a location that the vertex entry does not write, or with another type or interpolation, a vertex entry reads a vertex attribute, or a fragment entry does not write the output that its target needs |
| `program.not_built` | The build lacks shader reflection. |
| `program.over_web_limits` | A pass exceeds a WebGPU limit. Examples include too many storage buffers, sampled textures or inter-stage variables, and too much workgroup memory. |
| `program.reserved_name` | A file declares a reserved Caliper name or a name with a double underscore |
| `program.resource_too_large` | A texture exceeds the dimensions that the piece declares. |
| `program.resources_unavailable` | The attached script takes no pieces |
| `program.target_cycle` | A pass reads its own target, or a target before a pass writes it |
| `program.unknown_resource` | A pass, an item map or a text table names no resource |
<!-- END checked registry cases src/compute/programs/pieces.h -->

The [piece limits](../reference/piece-format.md#quantitative-limits) give the stride, size and count limits.

<!-- by hand: See program.entry_stage in registry/codes.toml and entry() in src/compute/programs/piece_checks.cpp. -->
| Code in the Registry | Example | Manifest Result |
|---|---|---|
| `program.entry_stage` | An entry point of the wrong stage, none, or the name `main` | The manifest check returns `program.bad_pass` for `main`. |

The manifest check applies default WebGPU limits. Browser support also depends on the available device and the draw implementation. One stage binds at most 8 storage buffers. Published buffers, buffer inputs and draw buffers share seven slots beside the selection. The check counts published textures separately. The `var<workgroup>` variables of one compute pass use at most 16,384 bytes. The derive half counts the storage buffers of each pass after compilation, because a pass binds only what its entry point uses.

## Caliper Web

Library scene pieces require vertex storage.
On a WebGPU device in compatibility mode without vertex storage, Caliper Web reports `program.browser_refused` for each affected entity.

Caliper Web runs the same draw half from the same WGSL and the same declaration. It receives each draw half as `PROGRAM` from the script and the resources as `RESOURCE`. It checks names, files, imports, and the hash with the same code that the app compiles. A hash that differs from the pin refuses the program. It then gives each composed module to WebGPU. A compilation message or a refused pipeline refuses the program with `program.browser_refused`, and the line maps back to its file.

Caliper JS has no compiler of its own, because WebGPU keeps each draw inside its bindings. The instrument page reads its blueprint and resources through `page.snapshot`. The WebAssembly blueprint runtime draws its pieces. A program of a foreign blueprint stays in review there until the app reviews it. Caliper Web retains versions of published resources and selects a version for the cursor step. It keeps a version only of a resource that the piece publishes, with at most the declared count and bytes, and it holds at most 16 programs of a script within a 512 MiB total budget. Without timestamps, the frame time stays unknown, and only 30 frames in a row over 250 ms record a `program.draw_over_time` warning. The rules of late frames apply as in the app. Three late frames in a row give a workspace or inline piece the same warning, and a frame that is not done after 30 s stops it with `program.draw_timeout`.

## Builder Pane

The palette of the builder pane has a group Pieces. The palette lists pieces by `<name>@<version>` with their source and description. It omits built-in `panel_*` and `control_*` pieces. The pane refreshes the list when a piece command changes the workspace.

The row menu has Show Source and Fork. A workspace row also permits New Version and Remove.
Show Source displays each file as read-only text. Fork asks for the new workspace name.
New Version accepts source text from the clipboard and moves the matching pins in the open instrument.

A person drags a piece row onto the middle of a scene panel, or focuses a scene panel and uses Add. The pane then sends `program.create` with the pin of the piece and that panel. The pane binds no input. A piece with inputs is refused with `piece.bad_binding`, and the message says that the program must be written in the blueprint text. A drop that would make a new panel is refused with `program.bad_target`, because a piece makes no panel. A piece that only publishes needs no panel.

## MNIST Probe Instrument

The MNIST probe instrument verifies the full piece pipeline through `caliper-mcp` alone. An agent starts `sdk/python/caliper/examples/mnist.py` (`python -m caliper.examples.mnist`) as a managed run. The script trains the canonical PyTorch MNIST CNN and publishes `live:loss`, `live:accuracy`, `live:probe.images`, `live:probe.labels`, and `live:probe.logits`. The instrument puts two custom graphics in two scene panels with no built-in primitives, a multi-line chart with a legend, a two-tab curve strip, and a button that pauses the run.

The workspace pieces live in `tests/acceptance/programmable_graphics/pieces/`. The piece `digit_ring` computes per-digit probe accuracy, error counts, and confidence in its derive half. Its draw half renders ten 3-D columns on a ring with picks and digit labels. The piece `confusion_grid` computes the 10x10 row-normalized confusion matrix and draws it with a fragment-only pass and row labels. Its parameters follow the `digit` state and the last pick in `digits`.

The agent writes both pieces with `piece_check` and `piece_update`, and places them with `program_create`. After training improves probe accuracy, `cursor_set` scrubs between the first kept step and the live step. A pick with `selection_set` returns the digit fields, updates the `digit` state, and highlights the selected row in `confusion_grid`. An ablation on `fc1` drops probe accuracy, and a clear restores it. `run_fork` refuses with `run.fork_unavailable`.

## Limits

These parts are not built, and the pieces do not depend on them.

- Custom blend factors, targets wider than eight bits, indirect draws, storage textures, multisampling and node materials.
- A derive half that reads the output of another derive half.

- Resources as catalog sources, and recordings of resources.

- A preview of a piece from its sample.

Two points need care when a piece is written. Without multisampling, geometry thinner than one pixel aliases, thus a width of at least one pixel times the pixel ratio keeps it visible. The timestamp query is optional in WebGPU, thus a browser without it does not know the frame time, and it warns on a draw only when frames exceed 250 ms.

## Tests

[Testing](../development/testing.md) lists the tests of pieces. The test `tests/acceptance/piece_path/driver.py` follows one piece from its command to a pick on MNIST `live:fc1.weight`. The test `tests/interface/draw_parity/` compares Caliper App and Caliper Web on a recorded MNIST instrument (`tests/interface/draw_parity/dashboard/`). The tests `caliper_programmable_graphics_acceptance` and `caliper_dashboard_viewer_acceptance` build and inspect the MNIST probe instrument through `caliper-mcp`. Each refusal of this page has a test in `src/compute/programs/tests/test_pieces.cpp` or in the suite of the runtime that gives it.
