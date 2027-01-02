# Caliper Net 3.2

Caliper Net 3.2 extends [Caliper Net](wire-protocol.md) with scenes, GPU programs, interventions, resources, audio and timelines. The [control extensions](#control-extensions) include text parameters, interpretation, `session_ends`, finished runs, the control setting of a session, the change of its capabilities and full occlusion. The codecs also support `u16`, split updates, [text logs, bar charts and recordings](#timelines-text-logs-bar-charts-and-recordings). The frame layout, decode order and rules of 3.1 still apply.

!!! note "Protocol Version"
    Live senders write minor version 1. Peers select extensions by capability, and each 3.1 message keeps its meaning and encoding. The draft reserves minor version 2, kinds 6 through 9, dtype 6, capabilities and recording error codes. The message types `0x0070` through `0x0074`, `0x0078` through `0x007B` and `0x0080` through `0x0082` also remain provisional.

The header `sdk/c/include/caliper/live_net.h` declares most extensions in its 3.2 block. It declares `CALIPER_NET_CAP_SESSION_ENDS`, `CALIPER_NET_RUN_FINISHED` and `CALIPER_NET_PARAM_TEXT_MAX` earlier. The Python and TypeScript codecs share some enumerations across versions.

## Codecs

Caliper Py exposes the codec through `sdk/python/caliper/_wire.py`. It loads the wire modules and the helpers `_interpret_protocol.py` and `_intervention_protocol.py`. The C++ declarations are in `src/protocol/net/wire.h`, and Caliper JS uses `sdk/js/protocol/codec.ts`. The [golden frames](#golden-frames) give the same inputs to all three codecs.

The metadata tables give the JSON types in `registry/messages.toml`. An optional key can be absent. The type `any` means that the schema leaves the type open. The Meaning column gives the rules for each use. For example, a camera requires an integer for `width`, but a line can have a fractional width.

## Capability

A viewer announces `scenes` in HELLO. A producer or hub that sends scenes announces it in WELCOME. A hub also announces it to upstream producers. A producer lists kind 6 in VIEWS and sends scene messages only to peers that announce `scenes`. Other peers receive `unknown_view` in reply to SUBSCRIBE for a scene.

The `scenes` capability alone permits the `static` key because a scene needs static items even without a timeline. A scene accepts only the default data view and has no scene events.

Both senders of `caliper.serve()` publish [scenes from Caliper Py](../python/scene-calls.md). Caliper C++ provides `Session::scene()`. Caliper App, Caliper Viewer and the WebAssembly views announce `scenes`, `scene_pieces` and `resources`. They apply SCENE_TRANSFORMS and SCENE_CLASSES. In Caliper JS, `SocketClient` announces `scenes` for scene structure, and `<caliper-view>` delegates scene display to WebAssembly.

## Scene Kind

A scene is a tree of entities in one 2-D or 3-D space. The VIEWS entry has kind 6 and an empty `sources` list. The optional `scene` object gives the initial view. A viewer uses the defaults for absent or null settings.

<!-- BEGIN checked wire_protocol fields views.views[].scene -->
| Key | Type | Meaning |
|---|---|---|
| `space` | any, optional | The string `"3d"` (default) or `"2d"`. |
| `up` | any, optional | In 3-D, the vertical axis is `"+x"`, `"-x"`, `"+y"` (default), `"-y"`, `"+z"` or `"-z"`. In 2-D, y points down for `"-y"` (default), as in image pixels, or up for `"+y"`, as in a plot. |
| `units` | any, optional | A string of at most 15 bytes for display. The default is `"m"`. The viewer does not convert the values. |
| `view_camera` | any, optional | The entity path of a camera to look through, or an object with orbit settings. The viewer ignores this key for a 2-D scene. |
<!-- END checked wire_protocol fields views.views[].scene -->

The orbit settings are `target` (three numbers), `distance` (above 0), `azimuth` and `elevation`. Each key is optional. The viewer measures angles in degrees relative to `up`. The elevation ranges from −89 to 89 degrees. If the viewer cannot read the camera, it fits the scene to the view.

An **entity path** is 0 to 16 segments of `[A-Za-z0-9_.-]{1,63}` joined by `/`, at most 255 bytes, with no segment `.` or `..`. The empty path is the root, the scene's own space. An entity holds at most one batch of each part, and logging a part again at the same path replaces it.

## Dtype `u16`

<!-- BEGIN generated wire_protocol dtypes -->
| Id | Name | Item Size | NumPy | TypedArray |
|---|---|---|---|---|
| 6 | `u16` | 2 | `<u2` | `Uint16Array` |
<!-- END generated wire_protocol dtypes -->

`u16` carries depth images in stored units, such as millimeters, and segmentation images with class ids up to 65,535. From 3.2 a decoder checks the length of a `u16` section against its shape as it does for the other dtypes. `CaliperDType` in Caliper SDK (`sdk/instrument/include/caliper/tensor.h`) has no `u16`.

## Scene Data View

A subscription to a scene takes the default data view only: `data_view` absent, `{}`, or the resolved default itself. It resolves to:

<!-- output: Caliper Net scene data view resolver -->
```json
{"budget":{"max_extent":1024,"max_items":100000,"max_points":100000,"max_vertices":1000000},"entities":{"exclude":[],"include":["**"]}}
```

Any other data view is answered with `bad_data_view`. The producer applies the budget to points and line segments by stride sampling. It samples every array of the batch alike. It then sends `axes` with the batch, as a points snapshot does ([Payload axes](data-view-messages.md#payload-axes)). The other parts travel whole.

## Message Types

<!-- BEGIN checked wire_protocol messages -->
| Id | Name | Direction | Sections | Answer |
|---|---|---|---|---|
| `0x0070` | `scene_update` | producer to viewer or hub, hub to viewer | The arrays of one part, `stamp` | |
| `0x0071` | `scene_transforms` | producer to viewer or hub, hub to viewer | `matrices`, `stamps` or `stamp` | |
| `0x0072` | `scene_clear` | producer to viewer or hub, hub to viewer | `stamp` | |
| `0x0073` | `scene_classes` | producer to viewer or hub, hub to viewer | `stamp` | |
| `0x0074` | `text` | producer to viewer or hub, hub to viewer | `text`, `offsets`, `levels`, `stamps` or `stamp` | |
| `0x0078` | `recordings` | server to viewer | none | |
| `0x0079` | `recording_open` | viewer to server | none | `views` or `error` |
| `0x007a` | `cursor` | viewer to server | none | `time_state` |
| `0x007b` | `time_state` | server to viewer | none | |
| `0x0080` | `program` | viewer to producer or hub, hub to producer; for `resources`, also producer to viewer or hub, hub to viewer | `wgsl`, or `common`, `derive` and `draw` | `program_state` or `error`, from a producer only |
| `0x0081` | `program_state` | producer to viewer or hub, hub to viewer | none | |
| `0x0082` | `resource` | producer to viewer or hub, hub to viewer | `resource` | |
<!-- END checked wire_protocol messages -->

Each scene message identifies the subscription, scene, sequence number and time of the call. See [SCENE_UPDATE](#scene_update) for the common keys.

### Stamp

A **stamp** contains T signed 64-bit integers, one per timeline in the order of their ids. T ranges from 1 to 8 (`CALIPER_NET_MAX_TIMELINES`). The value −2<sup>63</sup> (`CALIPER_NET_STAMP_ABSENT`) means absent on that timeline. A scene message carries its stamp in the last section, `stamp`, i64 (T,). SCENE_TRANSFORMS may instead carry `stamps`, i64 (K, T), with one stamp per entity transform. A message with `static` true carries neither.

The senders of `caliper.serve()`, C++ `Session`, and the hub announce `timelines`. They declare the timelines `step` (sequence) and `time` (time, with an epoch) in VIEWS when the peer announces `timelines`. Each sender stamps every SNAPSHOT and every SERIES value with the checkpoint step at the call and the wall time in nanoseconds. A snapshot or series value thus keeps its own step when it arrives later. The in-process and shared-memory senders declare no timelines and send no stamp. A receiver checks a stamp and keeps it with the message.

The hub forwards `VIEWS.timelines` and retains SERIES stamps for viewers that announce `timelines`. Caliper App and Caliper Viewer use the stamped steps. The runner also announces `timelines`, and `RunConnection` reads the step from the snapshot stamp.

### scene_update

SCENE_UPDATE changes one part of one entity. The frame holds 0 to 8 sections. The part and the [piece form](#piece-form) determine which optional keys the sender must supply.

<!-- BEGIN checked wire_protocol fields scene_update -->
| Key | Type | Meaning |
|---|---|---|
| `sub` | integer | The unsigned 32-bit subscription number. |
| `view` | string | The name of the scene. |
| `seq` | integer | The producer increments this counter for each new message. When the producer sends the scene state again, each message keeps its original value. |
| `stamp_ns` | integer | The time of the call in nanoseconds on the monotonic clock of the producer. |
| `static` | boolean or null, optional | If true, the producer retains the item as part of the scene setup. A static item has no stamp. The default is false. |
| `state` | boolean or null, optional | True for a message in the scene state for a new subscription. The default is false. |
| `cursor` | integer or null, optional | The unsigned 32-bit generation of the TIME_STATE that this recorded message answers. |
| `path` | string | The entity path. |
| `part` | string | The part of the entity. The next table gives the names and layouts. |
| `axes` | array or null, optional | An array of [payload axes](data-view-messages.md#payload-axes) for the item dimension of a batch after sampling. |
| `items` | string or null, optional | The [item space](linked-selection-messages.md#item-spaces) for the rows of the batch. The peer must support `selection`. |
| `split` | object or null, optional | The position of this piece in a [split update](#split-updates). |
| `mode` | string or null, optional | For lines in array form, specify `segments`, `strips` or `edges`. The section layout below gives the vertices for each mode. |
| `color_per` | string or null, optional | For lines, this optional key specifies what the rows of `colors` and `values` belong to. The default is `vertex`. Use `strip` only for strips and `edge` only for edges. |
| `color` | array or null, optional | This optional color applies to all items. The array is `[r, g, b, a]` with four integers from 0 to 255. |
| `radius` | number or null, optional | This optional key gives one radius for all points, in scene units. The value must be greater than 0. `radii` gives one radius per point. If both keys are absent, points appear as discs of a few pixels. |
| `labels` | array or null, optional | For points and boxes, supply one string for all items or one per item. Use 1 to 4,096 strings of at most 63 bytes each. |
| `width` | number or null, optional | For lines, arrows and box edges, this key is optional. The width is in pixels and must be greater than 0. The default is 2. Cameras require an integer image width from 1 to 8,192 pixels. |
| `fill` | boolean or null, optional | For boxes, this optional flag also draws translucent faces when true. |
| `colormap` | integer or null, optional | As in SNAPSHOT, the colormap of `values` or of a depth image. The value is an integer. |
| `flags` | integer or null, optional | As in SNAPSHOT, the flags that select automatic ends of the colormap range. The value is an unsigned integer. |
| `stats` | array or null, optional | This key is optional. The producer computes `[values min, values max, x min, x max, y min, y max, z min, z max]` on its device. The z entries are 0 in 2-D. The values entries are 0 when `values` is absent. The array for a depth image is `[min, max]` of its nonzero depths in scene units. Caliper Py computes each range from its finite values. If a range has no finite values, both entries are null. A non-finite entry is null. |
| `vmin` | number or null, optional | As in SNAPSHOT, the fixed low end of the colormap range |
| `vmax` | number or null, optional | As in SNAPSHOT, the fixed high end of the colormap range |
| `form` | string or null, optional | Images require `color`, `depth`, `segmentation` or `encoded`. |
| `opacity` | number or null, optional | This key is optional for images. The value is from 0 to 1. |
| `scale` | number or null, optional | For depth images, this optional key gives the number of scene units per stored unit. The value must be greater than 0. |
| `cloud` | boolean or null, optional | For depth images, this optional flag also draws the back-projected point cloud when true. |
| `format` | string or null, optional | Encoded images require `jpeg` or `png`. The encoded image holds at most 16 MiB. |
| `fx` | number or null, optional | A camera requires a positive x focal length in pixels. |
| `fy` | number or null, optional | A camera requires a positive y focal length in pixels. |
| `cx` | number or null, optional | A camera requires the x coordinate of the principal point in pixels. |
| `cy` | number or null, optional | A camera requires the y coordinate of the principal point in pixels. |
| `height` | integer or null, optional | Cameras require an integer image height from 1 to 8,192 pixels. |
| `convention` | string or null, optional | A camera requires `rdf` (x right, y down, z forward) or `rub` (x right, y up, view along −z). |
| `plane_distance` | number or null, optional | This optional key gives the distance of the image plane in front of the camera, in scene units. The value must be greater than 0. |
| `arrays` | array, optional | The array names in [piece form](#piece-form), in section order. |
| `piece` | object, optional | The library piece for this part in [piece form](#piece-form). |
| `program` | string, optional | The ID of the scene program in [piece form](#piece-form). |
| `resources` | object, optional | The element count for each resource in [piece form](#piece-form). |
<!-- END checked wire_protocol fields scene_update -->

The next table lists the sections of each part in wire order. N is the item count. D is 3 in a 3-D scene and 2 in a 2-D scene or under a camera.

<!-- BEGIN checked wire_protocol scene-parts -->
| Part | Sections | Keys | Layout |
|---|---|---|---|
| `points` | `positions, colors, values, class_ids, radii` | `color, radius, labels, colormap, flags, vmin, vmax, stats` | `positions` f32 (N, D); `colors` u8 (N, 4); `values` f32 (N,); `class_ids` i32 (N,); `radii` f32 (N,) |
| `lines` | `positions, strip_lengths, indices, colors, values` | `mode, color_per, color, width, colormap, flags, vmin, vmax, stats` | `positions` f32 (V, D); `strip_lengths` i32 (S,) for strips or `indices` i32 (E, 2) for edges; `colors` u8 (V, 4), (S, 4) or (E, 4); `values` f32 (V,), (S,) or (E,) |
| `arrows` | `origins, vectors, colors, values` | `color, width, colormap, flags, vmin, vmax, stats` | `origins` f32 (N, D); `vectors` f32 (N, D); `colors` u8 (N, 4); `values` f32 (N,) |
| `boxes` | `centers, half_sizes, rotations, colors, class_ids` | `color, labels, fill, width, stats` | `centers` f32 (N, D); `half_sizes` f32 (N, D); `rotations` f32 (N, 4), 3-D only; `colors` u8 (N, 4); `class_ids` i32 (N,) |
| `mesh` | `positions, indices, normals, colors, values, uvs, texture` | `color, colormap, flags, vmin, vmax, stats` | `positions` f32 (V, D); `indices` i32 (T, 3); `normals` f32 (V, 3); `colors` u8 (V, 4); `values` f32 (V,); `uvs` f32 (V, 2); `texture` u8 (H, W, 4) |
| `image` | `pixels` | `form, opacity, scale, cloud, colormap, flags, vmin, vmax, format, stats` | `pixels`: u8 (H, W, 4) or (H, W) for `color`; f32 or u16 (H, W) for `depth`; u16 or u8 (H, W) for `segmentation`; u8 (B,) for `encoded` |
| `camera` | `none` | `fx, fy, cx, cy, width, height, convention, plane_distance` | none |
<!-- END checked wire_protocol scene-parts -->

For `segments`, V is even and vertices 2k and 2k + 1 form segment k. For `strips`, each entry of `strip_lengths` is at least 1 and the sum is V. For `edges`, row k of `indices` gives the two vertices of edge k.

The first array of each part is required, and so are `vectors` of arrows, `half_sizes` of boxes, `strip_lengths` of strips and `indices` of edges; the other sections are optional. An item's color comes from `colors`, else from `values` through the colormap, else from its class id, else from `color`, else from the viewer's default; `colors` and `values` together are refused, and a mesh takes at most one of `colors`, `values` and `uvs`, with `uvs` and `texture` together or not at all. A mesh without `indices` takes each three vertices as a triangle, so V is a multiple of 3. Index values are never checked by a receiver: an index out of range draws as the last vertex, by the index-clamp contract. An image and a texture are at most 8,192 pixels on a side. A camera part carries no array. N, V, T and E are at most 4,194,304 for points, vertices, triangles and edges, and N and S at most 1,048,576 for arrows, boxes and strips.

### Piece Form

A viewer that announces `scene_pieces` beside `scenes` receives every drawable batch in the piece form. The producer also announces this capability. A peer without it receives scene structure only: cameras, transforms, class tables, and clears. New senders never emit per-shape arrays. The array sections above describe the read-only form of saved recordings.

In the piece form, the arrays of the batch travel as the RESOURCE versions of a scene program ([`resource`](#resource)), and the SCENE_UPDATE that follows them names them. A scene program is an instance of the part's library piece, which every viewer that announces `scene_pieces` has built in. Its id is `scene.` followed by 1 to 9 decimal digits, a form that no program of a blueprint can take, because the id of a blueprint program has no dot. The producer gives each scene, entity path and part its own scene program, and keeps it. The `step` of such a RESOURCE is the run's step at the call, or 0 before the first step. A version of more than 8 MiB travels as RESOURCE parts, as the versions of other programs do. The producer sends the RESOURCE versions of the batch and then its update on the same subscription, one frame after the other, and the scene's state for a new subscription sends each held batch the same way.

<!-- BEGIN checked wire_protocol piece-form -->
| Key | Type | Meaning |
|---|---|---|
| `arrays` | array of strings | The arrays of the part that the batch held, in the order of the table above, from the part's first array |
| `piece` | object | The library piece: `name` (the library piece below) and `version` (1), with an optional `hash` |
| `program` | string | The scene program whose versions came just before the update |
| `resources` | object | Each resource id of the piece, with the count of the version that came before the update |
<!-- END checked wire_protocol piece-form -->

The update in the piece form carries every key of its part as before, and `axes` and `items`, but no array section and no `split`. After `items`, the C++ decoder validates `split` as an optional object before it dispatches on `program`. A decoder requires valid `program`, `piece` (whose name must fit the part), `resources`, and `arrays` keys, and refuses any non-null `split`. It also checks the part's keys, image `form` compatibility with `piece`, absence of array sections, and the stamp.

The resources hold the bytes that the piece's derive half writes, and the producer writes them from its arrays without a derive pass:

<!-- BEGIN checked wire_protocol piece-resources -->
| Piece | Resource | Element | Bytes of One Element |
|---|---|---|---|
| `arrows@1` | `arrows` | Origin, color bits, vector, source index | 32 |
| `arrows@1` | `info` | Value range and flags | 12 |
| `boxes@1` | `boxes` | Center, half size, rotation, colors, source index, label index | 64 |
| `boxes@1` | `names` | Label text. The update also carries labels in its metadata. | 64 |
| `depth@1` | `pixels` | Scaled f32 bits in an `r32uint` texture | 4 |
| `depth@1` | `info` | Size, identity pose, finite range | 96 |
| `image@1` | `pixels` | The texels of an `rgba8unorm` texture whose `width` and `height` are the image's, one packed RGBA a pixel, row by row; a gray image repeats its value in red, green, and blue with alpha 255 | 4 |
| `image@1` | `info` | The width, the height, the channels (1 or 4) and 0 as u32, then the identity as four columns of four f32 | 80 |
| `lines@1` | `segments` | Expanded endpoints with color bits | 32 |
| `lines@1` | `picks` | Source indices | 8 |
| `lines@1` | `info` | Value range and flags | 12 |
| `mesh@1` | `vertices` | Position, value, normal, color | 32 |
| `mesh@1` | `attributes` | Source index and UV | 12 |
| `mesh@1` | `info` | Alpha flag | 4 |
| `mesh@1` | `faces` | Clamped indices | 4 |
| `mesh@1` | `tex` | RGBA texture | 4 |
| `points@1` | `points` | x, y and z as f32 (z is 0 in 2-D), the radius as f32 (the row's from `radii`, else `radius`, else 1), then a u32: the packed RGBA of `colors` (r, g, b and a from the low byte), else the bits of the f32 of `values`, else the class id of `class_ids`, else the bits of a NaN; then the row as u32 and 8 bytes of zero | 32 |
| `segmentation@1` | `pixels` | Class IDs in an `r32uint` texture | 4 |
| `segmentation@1` | `palette` | 65,536 class colors | 4 |
| `segmentation@1` | `info` | Size and identity pose | 80 |
<!-- END checked wire_protocol piece-resources -->

Lines also carry bounded `source_*` buffers for the arrays listed in the update. Expanded segments cannot preserve unused indexed vertices or one-position strips. These buffers preserve bounds, selection, and labels. Each buffer uses its original row stride and count.

Points and boxes retain `source_class_ids` beside explicit colors. Depth pixels hold f32 values in scene units, with `scale` set to 1. This canonical form needs no duplicate source texture. The fourth size word in depth `info` is 4.

In segmentation `info`, that word records the width of a class ID in bytes: 1 for a `u8` mask and 2 for each other mask, which the producer converts to `u16`. The viewer validates these host resources and excludes them from draw inputs.

Encoded PNG and JPEG calls become `image@1` texture resources after bounded decode on the producer network thread. The update then has `form` `color`. Malformed or oversized images produce a warning and no drawable update.

A viewer keeps the newest version of each resource of each scene program, apart from the resources of other programs, and takes them with the update that names them, when their counts match `resources`. It drops an update whose versions did not come, and notes it in the scene view. It rebuilds the arrays from the bytes in the dimension of the entity's rows, writes the class colors from the scene's class table into the bits of a class id, and draws the received bytes with its own library piece of that name and version.

### scene_transforms

SCENE_TRANSFORMS sets one 4 × 4 matrix for each of K entities in one scene.

<!-- BEGIN checked wire_protocol fields scene_transforms -->
| Key | Type | Meaning |
|---|---|---|
| `sub` | integer | The unsigned 32-bit subscription number. |
| `view` | string | The name of the scene. |
| `seq` | integer | The [scene message counter](#scene_update). |
| `stamp_ns` | integer | The time of the call in nanoseconds on the producer clock. |
| `static` | boolean or null, optional | True for a static item. The default is false. |
| `state` | boolean or null, optional | True for a message in the initial scene state. The default is false. |
| `cursor` | integer or null, optional | The generation of the [TIME_STATE](#recording-messages) that this message answers. |
| `paths` | array | An array of 1 to 1,024 distinct entity paths. The root is not permitted. |
<!-- END checked wire_protocol fields scene_transforms -->

The `matrices` section has dtype `f32` and shape `(K, 16)`. Row k gives the transform of `paths[k]` in column-major order, as in a geometry instance pose. The optional `stamp` section holds one `i64` stamp of shape `(T,)` for all transforms. The alternative `stamps` section holds one stamp per transform with shape `(K, T)`. See [Stamp](#stamp).

A static entity transform travels in a message of its own with `static` true. SCENE_CLEAR with `parts` `["transform"]` removes one.

### scene_clear

<!-- BEGIN checked wire_protocol fields scene_clear -->
| Key | Type | Meaning |
|---|---|---|
| `sub` | integer | The unsigned 32-bit subscription number. |
| `view` | string | The name of the scene. |
| `seq` | integer | The [scene message counter](#scene_update). |
| `stamp_ns` | integer | The time of the call in nanoseconds on the producer clock. |
| `static` | boolean or null, optional | True for a static item. The default is false. |
| `state` | boolean or null, optional | True for a message in the initial scene state. The default is false. |
| `cursor` | integer or null, optional | The generation of the [TIME_STATE](#recording-messages) that this message answers. |
| `path` | string | The entity to clear. |
| `recursive` | boolean or null, optional | If true, clear the subtree too. The default is false. |
| `reset` | boolean or null, optional | True to clear the entire scene, including static items. Only the first message of a scene state can set this flag, with `path` equal to `""`. |
| `parts` | array or null, optional | A nonempty array of part names from [SCENE_UPDATE](#scene_update) or `transform`. The default is all parts. |
<!-- END checked wire_protocol fields scene_clear -->

A clear removes the parts it names from its entity, or its subtree, and leaves static parts unless it is itself static.

### scene_classes

<!-- BEGIN checked wire_protocol fields scene_classes -->
| Key | Type | Meaning |
|---|---|---|
| `sub` | integer | The unsigned 32-bit subscription number. |
| `view` | string | The name of the scene. |
| `seq` | integer | The [scene message counter](#scene_update). |
| `stamp_ns` | integer | The time of the call in nanoseconds on the producer clock. |
| `static` | boolean or null, optional | True for a static item. The default is false. |
| `state` | boolean or null, optional | True for a message in the initial scene state. The default is false. |
| `cursor` | integer or null, optional | The generation of the [TIME_STATE](#recording-messages) that this message answers. |
| `classes` | array | At most 4,096 objects in ascending `id` order without repeats. Each `id` ranges from 0 to 65,535. Each object also has a `label` of at most 63 bytes and a `color` array `[r, g, b, a]`. |
<!-- END checked wire_protocol fields scene_classes -->

A scene has one class table. The table of a message replaces it whole, and an empty list empties it. A static table and a table without `static` replace each other.

## Scene State for a New Subscription

When a subscription to a scene opens, the producer first sends the scene's state. Each message has `state` true. The producer sends SCENE_CLEAR with `path` `""` and `reset` true. It then sends SCENE_CLASSES if the scene has a class table. Next, the producer sends all entity transforms in SCENE_TRANSFORMS messages. It sends static entity transforms separately from the others.

Finally, the producer sends a SCENE_UPDATE for each camera and each batch it holds. It uses the byte order of their paths. Within a path, the producer uses the order of the parts in the table above. It holds the class table, the entity transforms, the cameras and every static item, which it copies once at the call even while nothing is attached, and the newest batch it still has of each other entity part, which exists only for the batches it sent while some subscription was open. A viewer draws an entity whose batch was not held from its next update.

## Flow Control

The rules of [Flow control](wire-protocol.md#flow-control) hold, with these additions:

- Per subscription, a sender keeps at most one pending SCENE_UPDATE for each entity path and part, which a newer one replaces. Pending entity transforms merge into one SCENE_TRANSFORMS, the newest per path and the static ones apart, and a newer SCENE_CLASSES replaces a pending one.
- The sender sends a scene's state before any later message of that scene. It never drops a SCENE_CLEAR. SCENE_CLEAR drops the pending updates and entity transforms that it clears if they entered the queue before it.
- `max_rate` applies to each entity part of a scene. Entity transforms, cameras, class tables and clears are not limited.
- Among pending data, series go first, then scene messages, then snapshots. The native sender of Caliper Py and Caliper C++ queues its scene messages as control frames, with at most two frames queued at once. Thus they still coalesce in the producer while a viewer drains slowly.

## Hub Forwarding

The hub announces `scenes` to producers and viewers. It removes the views of kind 6 from the VIEWS it sends to a viewer without `scenes`, and refuses that viewer's SUBSCRIBE to one with `unknown_view`. It forwards the scene messages to the viewers of the producer subscription, rewriting `sub` and sharing the payload sections, with the flow control above per viewer. Of the messages that go to a viewer in order, clears and states, it keeps at most 2 × `CALIPER_NET_MAX_BATCHES` waiting: a reset drops what waits before it, and past that bound the hub's own state replaces what waits.

For a late viewer it keeps, per producer subscription, the newest batch of each entity part, the class table and the newest entity transform of each entity, a clear removing what it clears and a reset all of it, and sends them as the scene's state, opened by its own SCENE_CLEAR with `reset`. A viewer's pending entity transforms merge into one SCENE_TRANSFORMS, the newest per entity, and a camera and a class table are not held to the viewer's `max_rate`.

The hub assembles the pieces of a split update before it forwards them. It then sends and keeps the result as one update, in order. It replaces only the whole update. It drops a piece if it does not hold piece 0 of that update.

The hub announces `scene_pieces` to producers and viewers. It keeps the newest RESOURCE version of each scene program apart from its program route, and the update in the piece form that names it takes it into one bundle, which the hub then forwards, keeps, replaces and clears as one update, the RESOURCE frames first and as they came. It drops an update whose versions did not come before it. It sends a bundle only to a viewer that announced `scene_pieces`.

What it keeps counts toward its budget of retained bytes. The hub forgets a scene's state when the hub exceeds that budget or holds more than `CALIPER_NET_MAX_BATCHES` batches of one scene. This applies to any scene, even one that viewers watch. Those viewers continue to receive the scene. When a later viewer subscribes, the hub subscribes again at the producer. The fresh state from the producer reaches that viewer.

## Limits

<!-- BEGIN checked wire_protocol limits -->
| Constant | Value | Meaning |
|---|---|---|
| `CALIPER_NET_PATH_MAX` | 255 | Bytes of an entity path |
| `CALIPER_NET_PATH_SEGMENTS_MAX` | 16 | Segments of an entity path |
| `CALIPER_NET_UNITS_MAX` | 15 | Bytes of a scene's unit note |
| `CALIPER_NET_MAX_ENTITIES` | 1,024 | Entities of a scene, which the producer enforces |
| `CALIPER_NET_MAX_BATCHES` | 2,048 | Batches of a scene, which the producer enforces |
| `CALIPER_NET_MAX_BATCH_POINTS` | 4,194,304 | Points, line vertices, index-pair edges, mesh vertices and triangles of a batch |
| `CALIPER_NET_MAX_BATCH_ITEMS` | 1,048,576 | Arrows, boxes and line strips of a batch |
| `CALIPER_NET_MAX_LABELS` | 4,096 | Labels of a batch, each of at most 63 bytes |
| `CALIPER_NET_MAX_CLASSES` | 4,096 | Entries of a class table |
| `CALIPER_NET_MAX_CLASS_ID` | 65,535 | The largest class id |
| `CALIPER_NET_MAX_IMAGE_SIDE` | 8,192 | Pixels on a side of an image or a texture |
| `CALIPER_NET_MAX_ENCODED_BYTES` | 16,777,216 | Bytes of an encoded frame |
| `CALIPER_NET_MAX_TRANSFORMS` | 1,024 | Entity transforms in one SCENE_TRANSFORMS |
| `CALIPER_NET_MAX_TIMELINES` | 8 | Values of a stamp |
| `CALIPER_NET_SCENE_DEFAULT_MAX_ITEMS` | 100,000 | Default `max_items` of a scene data view |
| `CALIPER_NET_SCENE_LIMIT_MAX_ITEMS` | 1,048,576 | Largest `max_items` |
| `CALIPER_NET_SCENE_DEFAULT_MAX_VERTICES` | 1,000,000 | Default `max_vertices` |
| `CALIPER_NET_SCENE_LIMIT_MAX_VERTICES` | 4,194,304 | Largest `max_vertices` |
| `CALIPER_NET_SCENE_DEFAULT_MAX_EXTENT` | 1,024 | Default `max_extent` |
| `CALIPER_NET_SCENE_LIMIT_MAX_EXTENT` | 8,192 | Largest `max_extent` |
| `CALIPER_NET_STAMP_TEXT_MAX` | 20 | Characters of stamp text |
| `CALIPER_NET_MAX_PIECES` | 16 | Pieces of a split update |
| `CALIPER_NET_MAX_UPDATE_BYTES` | 536,870,912 | Bytes of a whole split update |
| `CALIPER_NET_MAX_INCOMPLETE_UPDATES` | 2 | Incomplete split updates a receiver holds per subscription |
| `CALIPER_NET_TEXT_LINE_MAX` | 4,096 | Bytes of a text line |
| `CALIPER_NET_TEXT_MAX_LINES` | 65,536 | Lines in one TEXT |
| `CALIPER_NET_TEXT_RETAIN_MIN` | 4,096 | Lines a producer retains per text log, at least |
| `CALIPER_NET_MAX_BARS` | 4,096 | Bars of a snapshot |
| `CALIPER_NET_MAX_RECORDINGS` | 1,024 | Recordings in RECORDINGS |
| `CALIPER_NET_MAX_RECORDED` | 64 | Recorded data views of a view in VIEWS |
| `CALIPER_NET_MAX_CURSOR_STEP` | 1,000 | Positions a CURSOR `step` moves, either way |
| `CALIPER_NET_CURSOR_RATE_HZ` | 30 | CURSOR messages a viewer sends a second, at most |
| `CALIPER_NET_TIME_STATE_RATE_HZ` | 30 | TIME_STATE messages a server sends a second while playing, at most |
| `CALIPER_NET_MIN_SPEED` | 0.0625 | The slowest playback speed, 1/16 |
| `CALIPER_NET_MAX_SPEED` | 64 | The fastest playback speed |
| `CALIPER_NET_RECORDING_LINGER_MS` | 600,000 | How long an opened recording without viewers stays listed |
<!-- END checked wire_protocol limits -->

A scene batch can hold up to `CALIPER_NET_MAX_UPDATE_BYTES` (512 MiB), and Caliper Py refuses a larger batch at the call. In the piece form (`scene_pieces`), Caliper Py splits each resource above 8 MiB into RESOURCE parts. Each buffer resource holds up to 128 MiB (`CALIPER_NET_RESOURCE_VERSION_MAX_BYTES`), and each texture resource holds up to 256 MiB (`CALIPER_NET_RESOURCE_TEXTURE_VERSION_MAX_BYTES`). Caliper Py and Caliper C++ refuse a batch with a larger resource at the call. For array-form SCENE_UPDATE messages above 64 MiB, `caliper._wire.split_update` splits an update into up to `CALIPER_NET_MAX_PIECES` (16) pieces.

## Error Codes and Check Order

<!-- BEGIN checked wire_protocol errors -->
| Code | Meaning |
|---|---|
| `unknown_recording` | RECORDING_OPEN named a recording the server does not list |
| `bad_recording` | The recording's file failed a check of the recording format |
| `not_seekable` | CURSOR for a session without a recording the server holds |
| `bad_cursor` | CURSOR with malformed stamp text, a field of its op missing or out of range, an unknown timeline, or `follow` on an ended session |
<!-- END checked wire_protocol errors -->

A scene message that breaks this page is answered with ERROR `bad_request`, as any invalid message. The three codecs check a message's keys and sections in the same order, so that all of them answer a frame with the same code: the common keys (`sub`, `view`, `seq`, `stamp_ns`), then for SCENE_UPDATE `path` and `part`, then `static`, `state`, `cursor`, `axes` and `items`, then the part's keys in the order of the table, then its sections in the order of the table, and last the stamp.

## Versioning

A receiver of this version handles the rest of the 3.2 draft by the rules of [Versioning](wire-protocol.md#versioning):

<!-- by hand: No declaration maps each incoming message to a viewer action and reply. -->
| What arrives | What the receiver does |
|---|---|
| A piece of a split update (the key `split`) at a viewer that does not assemble them | Ignores the message and answers ERROR `unsupported` |
| A part or form that the viewer does not draw (the native and Caliper Web scene views draw all except encoded images) | Ignores the message, answers ERROR `unsupported`, and notes it in the scene view |
| An update in the piece form whose RESOURCE versions did not come just before it, or whose piece, version or resource layout the viewer does not have | Drops the update and says so in the scene view |
| A section the viewer does not use, such as `stamp` | Ignores the section, says so in the scene view, and draws the rest of the message |
| An unknown part, a bad entity path, a section of the wrong dtype or shape, strip lengths that do not add up, or a batch over a limit | Answers ERROR `bad_request` |

A 3.1 peer does not announce `scenes`, thus it receives no scene view and no scene message. A 3.1 decoder finds the 3.2 frames well formed, with their message types unknown to it. Caliper Py sends drawable batches in the piece form (`scene_pieces`). A viewer that announces `scenes` without `scene_pieces` receives scene structure only: cameras, entity transforms, class tables, and clears. This rule applies both directly from Caliper Py and behind a hub. Codecs and `SplitUpdates` continue to decode and assemble per-shape and split updates.

## Readings of the Draft

Where the draft of 3.2 is silent or ambiguous, this version reads it as follows:

<!-- by hand: These interpretations resolve ambiguities in the draft. -->
| Point | Reading |
|---|---|
| The number of values of a stamp | From 1 to `CALIPER_NET_MAX_TIMELINES` |
| `labels` | Always an array: one string for all items, or one per item |
| `stats` | Accepted on every part but `camera`, since the scene view fits its camera to the bounds; a depth image's are its range in scene units |
| Image keys | One list for every form; a receiver uses the keys that apply to the form |
| `format` of an encoded image and `convention` of a camera | Required, as the draft lists them without "optional" |
| `cx` and `cy` of a camera | Required. Caliper Py fills the image center |
| An entry of the class table | `id`, `label`, and `color` are all required. Caliper Py fills a color from the categorical palette when the script gives none |
| `normals` of a mesh | (V, 3) in every space |
| An empty class table, an empty batch | Well formed: they empty the table or remove the part |
| The keys `first` and `rows` of `split` | Objects from array names to rows, so that a piece names the arrays it holds; the stamp is not cut and travels whole in every piece |
| The order of the pieces | A sender sends piece 0 first; a receiver drops a piece of an update whose piece 0 it does not hold |
| CURSOR | A missing or wrong `request_id` or `op` is `bad_request`; any other field of the op, `bad_cursor`. Fields of other ops are dropped, and `count` of `step` is required |
| A decimated series | `indices` and `decimated` go together, and its values need not follow `start` one by one |
| `static` and stamps | A static item carries no stamp section; TEXT and CONTROLS carry no `static`, as drafted |
| TIME_STATE | `cursor` is always written, null while following and stamp text otherwise |
| An empty snapshot | Carries no section at all |
| An image's `opacity`, `scale` and `cloud` when absent | The scene view takes the scene model's defaults: opacity 1, or 0.5 for segmentation; scale 1 for f32 depths and 0.001 for u16; a cloud for a depth image under a camera |

## Timelines, Text Logs, Bar Charts and Recordings

The codecs build all of these parts of the draft. Senders and the hub send timelines and stamps on SNAPSHOT and SERIES frames, while no producer or server sends text logs, bar charts, or recordings. Each belongs to a capability, which a peer announces as it does `scenes`:

<!-- BEGIN checked wire_protocol timeline-capabilities -->
| Capability | Adds |
|---|---|
| `timelines` | The VIEWS key `timelines`; the section `stamp` of SNAPSHOT and CONTROLS, `stamp` or `stamps` of SERIES and TEXT; the key `static` of SNAPSHOT |
| `text` | The kind `text` (7) and TEXT |
| `bars` | The kind `bars` (8), a SNAPSHOT of that kind |
| `recordings` | RECORDINGS, RECORDING_OPEN, CURSOR and TIME_STATE; the session key `recording`; the VIEWS key `recorded`; the keys `cursor` and `empty` of data messages; the SERIES section `indices` and key `decimated` |
<!-- END checked wire_protocol timeline-capabilities -->

### Timelines and Stamps

VIEWS may carry `timelines` with 2 to 8 objects `{"name", "kind", "epoch"}` in the order of their ids. Each `name` is unique and contains 1 to 63 bytes of `[A-Za-z0-9_.-]`. The `kind` is `sequence` or `time`. The optional `epoch` is a boolean. The first two timelines are `step` (sequence) and `time` (time).

A stamp has one value per timeline. SNAPSHOT and CONTROLS take the `stamp` section i64 (T,). SERIES takes `stamps` i64 (M, T) for a stamp per value or `stamp` i64 (T,) for all values. A SNAPSHOT with `static` true carries no stamp. **Stamp text**, where a stamp value travels in metadata, is decimal digits with an optional leading minus, at most 20 characters, within the signed 64-bit range, such as `"1763200000123456789"`.

### `text`

TEXT appends M lines to a text log of kind 7. The frame has three sections, or four if it includes stamps.

<!-- BEGIN checked wire_protocol fields text -->
| Key | Type | Meaning |
|---|---|---|
| `sub` | integer | The subscription number, as in [SERIES](data-messages.md#series). |
| `view` | string | The name of the text log. |
| `start` | integer | The absolute index of the first line. `start` + M ≤ `total`. |
| `total` | integer | The total number of lines in the log, including lines the sender no longer holds. |
| `stamp_ns` | integer | The time of the call in nanoseconds, as in [SERIES](data-messages.md#series). |
| `cursor` | integer or null, optional | The generation of the [TIME_STATE](#recording-messages) that this message answers. |
| `dropped` | integer or null, optional | The number of lines before `start` that the sender no longer holds. |
<!-- END checked wire_protocol fields text -->

The `text` section holds L bytes of UTF-8 text in a `u8` array of shape `(L,)`. The `offsets` section holds an `i32` array of shape `(M + 1,)`. Line i starts at `offsets[i]` and ends before `offsets[i + 1]`. The offsets start at 0, never decrease and end at L.

The `levels` section holds a `u8` array of shape `(M,)`. Each entry gives the level of one line (0 debug, 1 info, 2 warning, 3 error). The optional `stamp` section holds one `i64` stamp of shape `(T,)` for all lines. The alternative `stamps` section holds one stamp per line with shape `(M, T)`.

M is 1 to 65,536, and each line is at most 4,096 bytes of valid UTF-8. A text log's data view is a series': `{"budget": {"max_backfill": n}}`.

### Bar Charts

A bar chart is a SNAPSHOT of kind 8 with the section `data` f32 (B,), 1 ≤ B ≤ 4,096, and optionally the section `colors` u8 (B, 4), `labels`, exactly B strings of at most 63 bytes, `horizontal`, a boolean, and `stats` `[min, max]`. Its data view is a histogram's with exactly one kept dim of at most 4,096 positions, and its payload axis is that dim.

### Split Updates

An update whose frame would pass 64 MiB travels as 2 to 16 SCENE_UPDATE pieces with the same `path`, `part`, `seq` and stamp and the key `split`:

<!-- BEGIN checked wire_protocol fields scene_update.split -->
| Key | Type | Meaning |
|---|---|---|
| `update` | integer | The counter of split updates for the scene. |
| `pieces` | integer | The number of pieces, from 2 to 16. |
| `piece` | integer | The index of this piece, from 0. |
| `first` | object | The first row in the complete array for each array section of this piece. Each key is a section name. |
| `rows` | object or null, optional | Piece 0 requires the total row count for each array name. Omit this map on later pieces. |
<!-- END checked wire_protocol fields scene_update.split -->

A piece holds a contiguous range of rows of some arrays, cut along their first axis, and the stamp whole; piece 0 carries the part's keys. The codecs check a piece's `split` and that `first` names exactly its arrays, and put the update together: `SplitUpdates` in Python and TypeScript and `wire::SplitUpdates` in C++ allocate each array when its first rows arrive, refuse a whole update over 512 MiB (`CALIPER_NET_MAX_UPDATE_BYTES`), overlapping rows, a piece twice or a piece that differs from piece 0, and check the whole update as an unsplit one once every piece and row has arrived. A newer update of the same entity part discards an incomplete one, and at most 2 incomplete updates are held per subscription, the oldest going first. In Caliper Py, `caliper._wire.split_update` creates these pieces for array-form updates and recording fixtures. Production senders use RESOURCE parts.

### Recording Messages

<!-- BEGIN checked wire_protocol recordings -->
| Message | Keys |
|---|---|
| RECORDINGS | `recordings`: at most 1,024 objects with `id` (1 to 63 bytes of `[A-Za-z0-9._-]`), `title`, `script`, `bytes`, `items`, `created_unix_ms` and `ended_unix_ms` (integers or null), `complete`, and `timelines`, each `{"name", "kind", "epoch", "min", "max"}` with `min` and `max` as stamp text |
| RECORDING_OPEN | `request_id` (uint32) and `recording`, a recording's id |
| CURSOR | `request_id`, `op` (`seek`, `play`, `pause`, `step` or `follow`); `seek` takes `timeline` and `value` (stamp text); `play` takes `timeline`, and optionally `speed` (1/16 to 64), `pace` (`recorded` or `even`) and `loop` (`[start, end]` as stamp text, start ≤ end, or null); `step` takes `timeline` and `count` (−1,000 to 1,000, not 0) |
| TIME_STATE | `session`, `generation` (uint32), `state` (`following`, `paused` or `playing`), `timeline`, `cursor` (stamp text, null exactly while following), `ranges` (an object from timeline names to `[min, max]` stamp text), `live`; optionally `request_id`, `speed`, `pace` and `loop` |
<!-- END checked wire_protocol recordings -->

A session in SESSIONS may carry `recording`, `{"id", "seekable", "complete"}`. A view in VIEWS may carry `recorded`, at most 64 resolved data views. SNAPSHOT, SERIES, TEXT and the scene messages may carry `cursor`, the generation of the TIME_STATE they answer; a SNAPSHOT with `empty` true carries no section; SERIES may carry the section `indices` i64 (M,), the absolute index of each value of a decimated series, with the key `decimated`, the bucket size.

## GPU Programs and Interventions

Caliper C++ `Session` provides `enable_programs()` and `enable_interventions()`. An agent writes a GPU program in WGSL over a live tensor, and the script runs it at the selected cadence. SCENE_UPDATE and SNAPSHOT carry the outputs. Two capabilities control these operations.

<!-- BEGIN checked wire_protocol program-capabilities -->
| Capability | Adds |
|---|---|
| `programs` | PROGRAM and PROGRAM_STATE. The C++ and Python codecs also support the SNAPSHOT key `cadence`. |
| `interventions` | The CONTROLS key `interventions` and the CONTROL op `intervene` ([Run control messages](run-control-messages.md#interventions)) |
<!-- END checked wire_protocol program-capabilities -->

Caliper Py announces both only beside `controls`, while hosted inference loads or while `caliper.watch(model)` is active with or without an optimizer. A peer with an open connection learns the start and the end from the [session list](connection-messages.md#capability-change). After the last watch ends, the script takes no programs until the next watch starts. A viewer sends PROGRAM only to a server that announced `programs`, and through a hub only to a session whose producer announced it. A PROGRAM needs the same permission as CONTROL: a server that does not allow control answers it with ERROR `forbidden`.

The wire protocol says that no message carries code. PROGRAM is the one exception. Its WGSL runs only on the GPU, after the sandbox checks of the script, with each tensor bound read-only, and never on the CPU.

### `program`

PROGRAM installs, replaces or removes a program. The `params` operation changes parameter values. A `set` with a declaration carries the UTF-8 source in the `wgsl` section of dtype `u8` and shape `(B,)`. The source has 1 to 65,536 bytes. The [instance form](#instance-form-of-program) uses separate sections. A `remove` carries no section.

<!-- BEGIN checked wire_protocol fields program -->
| Key | Type | Meaning |
|---|---|---|
| `request_id` | integer | The viewer supplies an unsigned 32-bit integer. PROGRAM_STATE or ERROR returns it. The producer uses 0 for an unsolicited instance. |
| `op` | string | The operation is `set`, `remove` or `params`. |
| `id` | string | Up to 55 bytes. Use a lowercase letter followed by characters from `[a-z0-9_-]`, or a qualified `operator.<id>.<n>` or `scene.<n>` identifier. |
| `params` | object or null, optional | The `params` operation requires 1 to 16 WGSL field names with finite numeric values. It carries no declaration or sections. An instance can also supply these values. |
| `declaration` | object, optional | A source installation requires the program declaration without `wgsl`. |
| `sha256` | string, optional | A source installation requires the SHA-256 of the source as 64 lowercase hex digits. |
| `scene` | string or null, optional | A geometry declaration requires the target scene name. |
| `piece` | object, optional | An instance requires a [piece reference](#instance-form-of-program). |
| `manifest` | object, optional | An instance requires the piece manifest. The receiver checks it before it runs either half. |
| `panel` | string or null, optional | The scene panel for the draw half. The name has 1 to 63 bytes. |
| `bind` | object or null, optional | At most 8 inputs. Each input has a WGSL name and a value of `live:<tensor>` or `program:<id>/<resource>`. The tensor name has 1 to 255 bytes. |
| `segments` | array or null, optional | At most 16 objects with `part`, `first_line` and `lines`. Each object locates a library module or `common.wgsl` in the `common` section. The first line number is at least 1. |
<!-- END checked wire_protocol fields program -->

The codecs check `output` first. Its `kind` is `geometry`, `pixels` or `tensor`. A tensor output has only `kind` and `shape`. The shape has 1 to 4 positive integers with a product of at most 1,000,000.

Geometry requires `part` (`points` or `lines`), `max_count` (1 to 1,000,000) and `arrays`. The array names are unique and include `positions`. Other permitted names are `colors`, `values` and `radii`. The `entity` path is optional. A pixel output requires `width` and `height` (1 to 2,048) and permits `format` (`rgba8unorm`).

Next, the codecs check optional `inputs`, `limits` and `workgroups`. Up to 8 inputs have the form `{var, source}`, with 1 to 255 bytes in `source`. The native decoder accepts `time_ms` from 0.01 through 50. The Python and JavaScript decoders accept positive values through 50. The sandbox requires at least 0.01 ms per pass. The other limits are `memory_mb` (1 to 512) and `every` (1 to 10,000). The three integers in `workgroups` range from 1 to 65,535.

The last checks cover optional `entry`, `params` and `builtin`. The declaration uses the same parameter format as the `params` operation. The name in `builtin` has 1 to 32 bytes. The script checks the hash against the source and refuses a mismatch with ERROR `bad_request`. Its sandbox checks the rest before any run.

### `program_state`

PROGRAM_STATE carries no section. The script sends one after each PROGRAM, with its `request_id`, and one without `request_id` after a change of a state and at most twice a second while a program runs. A viewer that attaches also gets one, so that it can remove the programs it no longer wants.

<!-- BEGIN checked wire_protocol fields program_state -->
| Key | Type | Meaning |
|---|---|---|
| `programs` | array | At most 16 status objects with unique IDs in installation order. |
| `request_id` | integer or null, optional | The unsigned 32-bit ID of the PROGRAM that this message answers. |
| `step` | integer or null, optional | The current step of the script. |
| `step_ms` | number or null, optional | The base step time in milliseconds. |
<!-- END checked wire_protocol fields program_state -->

A wire status item requires `id`, `kind` and `state`. The kinds are `geometry`, `pixels`, `tensor`, `operator` and `piece`. The states are `waiting`, `review`, `compiled`, `running`, `refused` and `stopped`. The `program.status` command also reports `host` and can include the viewer's `draw` status.

Optional fields can be null when unknown. The range of `every` and `every_min` is 1 to 10,000. The values of `last_pass_ms`, `median_pass_ms`, `last_cost_ms`, `step_ms`, `overhead_share` and `passes_per_s` are nonnegative numbers. The counters `last_step`, `runs`, `failed_passes`, `memory_bytes` and `memory_limit_bytes` are integers from 0 to 2^53 − 1. The string `sha256` is empty or has 64 hex digits.

Each optional diagnostic object (`error`, `warning` or `last_failure`) requires `code` and `message`. The unsigned 32-bit fields `line` and `column` can be absent or null. If the script cannot load the producer runtime, it returns a refused item with code `program.unavailable`.

`failed_passes` counts the GPU passes that the driver ends with an error. `last_failure` keeps the newest GPU diagnostic after `error` clears. Its optional `occurrence` increases for each failure that affects this program, including a device loss during another program's pass. The app can report a failure when recovery occurs between status updates.

A server refuses a PROGRAM with a non-fatal ERROR that names it in `in_reply_to` and `request_id`:

<!-- by hand: No declaration maps PROGRAM refusals to the producer and hub conditions. -->
| Code | Cause |
|---|---|
| `unsupported` | The viewer did not announce `programs`, the last list of the producer does not have it, or the session has ended |
| `forbidden` | The server does not allow control, or the token may only watch |
| `not_attached` | The viewer of a hub is not attached to a session |
| `bad_request` | The message breaks this page, or `sha256` is not the hash of the source |
| `limit` | The script holds 16 programs and the `id` is new, or the queue of a hub is busy |

The status list has no item for a program that the script refuses with `limit`. The app shows this program with the code `program.over_limits` when the last list names 16 programs that the page wants, and it sends the program again after it removes one. In each other case, `limit` can come from a busy hub, and the app sends the message again. A new program goes out at most three times in this way, and then its status shows the text of the error. An app sends its removals before its new programs. A removed program keeps its place in the script until its output is clear, and the answer to a new program that needs this place comes after that.

A hub maps the `request_id` of a PROGRAM as it maps the one of a CONTROL, and keeps the latest PROGRAM_STATE without `request_id` for a viewer that attaches later. It drops this message when the programs of the session end. The script removes every program when no viewer with `programs` stayed connected for 5 seconds, and the app sends each program again after it attaches.

Caliper Py uses the same interval for [interventions](run-control-messages.md#interventions). For interventions, the script checks for a connection that can control the run.

### Snapshot Cadence

The script runs the programs, the snapshots of the subscribed views and the chunks of the watched series at the passes of one cadence, which keeps their overhead inside a share of the training time: 2 % while a viewer subscribes, 4 % for programs alone. To a peer with `programs`, a SNAPSHOT taken at a pass may carry the key `cadence`, an object with these members:

<!-- BEGIN checked wire_protocol fields snapshot.cadence -->
| Key | Type | Meaning |
|---|---|---|
| `every` | any, optional | The integer number of steps between passes. |
| `passes_per_s` | any, optional | The rate of passes that took data, in passes per second over the last eight intervals, or null if unknown. |
| `step_ms` | any, optional | The measured time in milliseconds for a step without a pass, or null if unknown. |
| `pass_ms` | any, optional | The measured overhead of a pass in milliseconds, or null if unknown. |
| `share` | any, optional | The measured fraction of training time that the passes take, or null if unknown. |
| `budget` | any, optional | The target fraction of training time. The value is 0.02 while a viewer subscribes. |
| `limit` | any, optional | The string `budget` shows that the passes come less often than the views ask. The string `floor` marks a pass of the views alone, because their work is cheap or the run holds after the next step. The string `rate` shows that the views set the rate. |
<!-- END checked wire_protocol fields snapshot.cadence -->

A reader that does not know the key ignores it.

### Program Limits

<!-- BEGIN checked wire_protocol program-limits -->
| Constant | Value | Meaning |
|---|---|---|
| `CALIPER_NET_MAX_PROGRAMS` | 16 | Programs of a producer, and status items of PROGRAM_STATE |
| `CALIPER_NET_PROGRAM_ID_MAX` | 55 | Bytes of a program id |
| `CALIPER_NET_PROGRAM_SOURCE_MAX` | 65,536 | Bytes of the section `wgsl` |
| `CALIPER_NET_PROGRAM_STATE_RATE_HZ` | 2 | Unrequested PROGRAM_STATE messages a second, at most |
| `CALIPER_NET_POINT_MAX` | 255 | Bytes of an intervention point |
| `CALIPER_NET_MAX_POINTS_LISTED` | 4,096 | Points in the CONTROLS key `interventions` |
| `CALIPER_NET_MAX_INTERVENTIONS` | 64 | Interventions in the CONTROLS key `interventions` |
| `CALIPER_NET_PROGRAM_MAX_INPUTS` | 8 | Inputs of a declaration |
| `CALIPER_NET_PROGRAM_MAX_COUNT` | 1,000,000 | The largest `max_count` of a geometry output |
| `CALIPER_NET_PROGRAM_SIDE_MAX` | 2,048 | The largest `width` and `height` of a pixels output |
| `CALIPER_NET_PROGRAM_TIME_MS_MAX` | 50 | The largest `time_ms` |
| `CALIPER_NET_PROGRAM_MEMORY_MB_MAX` | 512 | The largest `memory_mb` |
| `CALIPER_NET_PROGRAM_EVERY_MAX` | 10,000 | The largest `every`, and the largest cadence |
| `CALIPER_NET_PROGRAM_WORKGROUPS_MAX` | 65,535 | The largest count of each of the three `workgroups` |
| `CALIPER_NET_TENSOR_NAME_MAX` | 255 | Bytes of an input's `source` |
<!-- END checked wire_protocol program-limits -->

## Programmable Graphics

An agent declares a whole graphic as a piece: a manifest and WGSL files with a derive half, which runs in the training script, and a draw half, which runs in the viewer. A program of an instrument is an instance of a piece. The capability `resources` adds the instance form of PROGRAM and the message RESOURCE, which carries the arrays that the derive half publishes. Caliper Py announces `resources` only beside `programs`, while hosted inference loads or while `caliper.watch(model)` is active with or without an optimizer. A viewer that draws pieces announces it in HELLO, and a hub announces it to producers and to viewers.

Caliper Py and Caliper C++ `Session` publish RESOURCE versions. Caliper App sends instances and receives resource versions. The WebAssembly views also receive these versions.

### Instance Form of `program`

A PROGRAM `set` that holds the key `piece` installs an instance of a piece. It has no `declaration`, `scene` or `sha256` and no section `wgsl`. A viewer sends it only to a producer that announced `resources`, else the producer or the hub answers with ERROR `unsupported`.

The [PROGRAM table](#program) gives the keys of both forms. The following table describes the `piece` object.

<!-- BEGIN checked wire_protocol fields program.piece -->
| Key | Type | Meaning |
|---|---|---|
| `name` | string | The piece name matches `[a-z][a-z0-9_]*` and has 1 to 32 bytes. |
| `version` | integer | The version ranges from 1 to 1,000,000. |
| `hash` | string | The prefix `sha256:` and 64 lowercase hex digits. |
| `from` | string or null, optional | The source is `library`, `workspace` or `inline`. |
<!-- END checked wire_protocol fields program.piece -->

The sections are UTF-8 text of dtype u8 and shape (B,), with the imports resolved. `common` holds the lib modules and `common.wgsl`, 1 to 589,824 bytes. `derive` and `draw` hold the halves, 1 to 65,536 bytes each. An instance carries `derive` or `draw` or both, and each receiver composes the prelude and the generated header itself.

The producer sends the instance to each viewer that announces `resources`. It uses `request_id` 0 when the viewer attaches and after each installation. Caliper Py sends each nonempty section of `common`, `derive` and `draw`. The pin hash covers `derive.wgsl`, thus the viewer needs that source to check the hash when the piece has a derive half. After removal, the producer sends PROGRAM `remove` with `request_id` 0. The viewer sends no reply.

PROGRAM_STATE gives an instance the status kind `piece`.

### `resource`

RESOURCE carries one version of one published resource of a program: the elements that the derive half wrote at one pass of the run's cadence. The producer sends it only to a viewer or a hub that announced `resources`. One message carries one resource, thus a large resource does not hold a small one back.

<!-- BEGIN checked wire_protocol fields resource -->
| Key | Type | Meaning |
|---|---|---|
| `program` | string | The program's id |
| `resource` | string | The resource's id, a WGSL name of 1 to 63 bytes that does not start with `__` |
| `step` | integer | The run's step at the pass is an integer from 0 to 2^53 − 1. It is the step stamp of the version. |
| `count` | integer | The number of valid elements is an unsigned 32-bit integer. |
| `stride` | integer | The number of bytes in one element is an integer multiple of 4 from 4 to 256. |
| `width` | integer or null, optional | A texture's width is an integer from 1 to 8,192. Specify both `width` and `height` or omit both. |
| `height` | integer or null, optional | A texture's height is an integer from 1 to 8,192. A texture has a stride of 4. Its `count` gives the number of 32-bit words in its texels. |
| `format` | string or null, optional | A texture's format: `rgba8unorm`, `r8unorm` or `r32uint`. It needs `width` and `height`, and `rgba8unorm` is the default when it is absent. The `count` is `width` times `height` for `rgba8unorm` and `r32uint`, and `width` times `height` plus 3, divided by 4 and rounded down, for `r8unorm` |
| `element` | string or null, optional | The type of the elements of a buffer of narrow elements: `u8` or `u16`. It needs `elements` and does not go with `width` |
| `elements` | integer or null, optional | The exact number of narrow elements is an unsigned 32-bit integer. Use it with `element`. The stride is 4. To calculate `count`, multiply `elements` by the bytes of one element (1 for `u8` or 2 for `u16`). Add 3, divide by 4, and round down. |
| `split` | object or null, optional | A part of a resource version ([Resource Parts](#resource-parts)) |
<!-- END checked wire_protocol fields resource -->

The section `resource` is of dtype u8 and shape (B,), and B is exactly `count` times `stride`, at most 67,043,328 bytes. A counted buffer with no valid element has `count` 0 and an empty section. The codecs check the keys in the order of the table, then that `count` is at most 67,043,328 divided by `stride`, and only then the section's length, thus no product of two values from the network can wrap. A texture's bytes are its texels in row order, packed into 32-bit words: one `rgba8unorm` or `r32uint` texel in each word, or four `r8unorm` texels in each word from the low byte up, with the last word padded with zeros. A buffer of narrow elements packs its elements into words in the same way, four `u8` or two `u16` in each word. The codecs check `width` and `height`, then `format`, then `element` and `elements`, and then `split`, as the table lists them.

### Resource Parts

A version whose section would pass one frame travels as 2 to 32 RESOURCE parts. Each part holds the keys of the whole version and the key `split`. The parts go in order on one connection, and each part holds whole elements, without gap or overlap.

<!-- BEGIN checked wire_protocol fields resource.split -->
| Key | Type | Meaning |
|---|---|---|
| `version` | integer | The sender's counter of versions in parts, from 0 to 2^53 − 1 |
| `parts` | integer | The number of parts, 2 to 32 (`CALIPER_NET_RESOURCE_MAX_PARTS`) |
| `part` | integer | This part's number, from 0 to `parts` − 1 |
| `first` | integer | The unsigned 32-bit index of the first element in this part. Part 0 starts at 0. |
<!-- END checked wire_protocol fields resource.split -->

The section of a part holds B bytes, more than 0 and a multiple of `stride`. The codecs check the keys of `split` in the order of the table. Then they check the byte limit before multiplication. A buffer holds at most 134,217,728 bytes, and a texture holds at most 268,435,456 bytes. The `count` must fit that limit divided by `stride`. The `first` index lies below `count`, and B divided by `stride` is at most `count` less `first`. Thus no product or sum of two values from the network can wrap.

A receiver puts the parts together with `SplitResources` in Python and TypeScript and `wire::SplitResources` in C++. Part 0 allocates `count` times `stride` bytes, which the check above bounds, and each part copies its elements in. The last part gives the whole version, which the receiver then treats as a version in one frame. Thus a viewer shows a version whole or not at all. These rules hold for each connection:

- A part whose version the receiver does not hold is dropped and counted. This is a part whose part 0 never came or was discarded.
- A part out of order, a part whose keys differ from those of part 0, and a last part that does not end at `count` are refused, and the receiver discards the version.
- Part 0 of a newer version of the same resource, or a version in one frame, discards an incomplete version.
- The receiver holds at most 2 incomplete versions (`CALIPER_NET_MAX_INCOMPLETE_UPDATES`), thus at most 512 MiB for two full textures. A third one discards the oldest.
- An incomplete version expires when 256 further RESOURCE frames (`CALIPER_NET_RESOURCE_PART_WAIT`) come on the connection before its next part.

A sender sends the parts of one version in order. Between two parts of a version, it sends fewer than 256 other RESOURCE frames. `resource_parts` in Python cuts a version into parts without a copy. The script cuts a version of more than 8 MiB into parts of 8 MiB. The hub keeps the frames of the parts until the version is whole, and then forwards and keeps them as one version.

### Resource Flow

A producer keeps at most one unsent RESOURCE for each resource of each program and connection, and a newer version replaces it, as with snapshots. A viewer that falls behind thus gets the newest version of each resource and loses the older ones. The script sends the frames of a pass in chunks of at most 8 MiB and 64 KiB. It sends the first chunk with the pass, and the other chunks at the next steps, each while the viewer's queue stays within that bound. A viewer takes no other pass until the chunks of a pass went. A hub forwards RESOURCE to each attached viewer that announced `resources`, with the same rule for each viewer, and it never sends one to another viewer. It forwards the parts of a version in parts only when the version is whole. It sends them to a viewer in order, one at a time, with at most one version in one frame between two parts, and a newer version of the same resource waits until they went. It forwards a viewer's PROGRAM to the producer as before, with its permission rules, and answers an instance with ERROR `unsupported` when the producer did not announce `resources`. It forwards a producer's PROGRAM to each attached viewer that announced `resources`.

The hub keeps the last draw half of each program and the newest version of each resource. When a viewer attaches, the hub offers the view list, then the retained draw halves and their resources. This order applies to an explicit ATTACH and to automatic attachment to a single run. A PROGRAM `remove`, or the draw half of another piece, drops what the hub keeps of the program. The same piece relayed again keeps its resources, thus a static resource, which the script publishes once, stays. The kept versions count toward the hub's budget of retained bytes, and a version over the budget is forwarded but not kept.

<!-- BEGIN checked wire_protocol resource-limits -->
| Constant | Value | Meaning |
|---|---|---|
| `CALIPER_NET_MAX_RESOURCES` | 8 | Resources of one program |
| `CALIPER_NET_RESOURCE_MAX_BYTES` | 67,043,328 | Bytes of the section `resource`: 64 MiB less 64 KiB, thus a version fits one frame with its metadata |
| `CALIPER_NET_RESOURCE_VERSION_MAX_BYTES` | 134,217,728 | Bytes of a buffer version in parts: 128 MiB, the largest storage binding of the default limits of WebGPU |
| `CALIPER_NET_RESOURCE_TEXTURE_VERSION_MAX_BYTES` | 268,435,456 | Bytes of a texture version in parts, for 8,192 by 8,192 four-byte texels |
| `CALIPER_NET_RESOURCE_MAX_PARTS` | 32 | Parts of one resource version |
| `CALIPER_NET_RESOURCE_PART_WAIT` | 256 | RESOURCE frames after which an incomplete version expires |
| `CALIPER_NET_RESOURCE_STRIDE_MAX` | 256 | The largest `stride` |
| `CALIPER_NET_RESOURCE_SIDE_MAX` | 8,192 | The largest `width` and `height` of a texture, the default largest 2-D texture of WebGPU |
| `CALIPER_NET_PIECE_NAME_MAX` | 32 | Bytes of a piece's name |
| `CALIPER_NET_PIECE_VERSION_MAX` | 1,000,000 | The largest version of a piece |
| `CALIPER_NET_PIECE_COMMON_MAX` | 589,824 | Bytes of the section `common`: eight lib modules and `common.wgsl` of 64 KiB each |
| `CALIPER_NET_PIECE_SEGMENTS_MAX` | 16 | Items of `segments` |
<!-- END checked wire_protocol resource-limits -->

## Control Extensions

The capabilities below extend `CONTROLS`, `CONTROL`, and `CONTROL_REPLY`. They use the existing message type IDs in `sdk/c/include/caliper/live_net.h`.

The C++, Python and TypeScript codecs support `interpret` requests and replies. The C++ and Python codecs also support `run.eval`, its binary CONTROL section `input` and `eval_full_occlude`. In Caliper Py, `WatchEvalService` serves evaluation requests on a watched model.

- **`text_params` (`CALIPER_NET_CAP_TEXT_PARAMS`):** Adds parameter type `text` (`CALIPER_NET_PARAM_TEXT`). Free-text parameter values hold valid UTF-8 without NUL characters and at most `CALIPER_NET_PARAM_TEXT_MAX` (4,096) bytes. Codecs enforce the same rules on both outbound and inbound `set` frames (`src/protocol/net/wire_controls.cpp`, `sdk/python/caliper/_wire_controls.py`, and `sdk/js/protocol/param-text.ts`).
- **`interpretation` (`CALIPER_NET_CAP_INTERPRETATION`):** Adds `CONTROL` op `interpret` (`CALIPER_NET_OP_INTERPRET`). Both peers must announce `interpretation`. Requests carry `interpretation = {"version": 1, "method": ..., "params": ...}`. The producer queues work for a step boundary, replies `queued` at once, and later sends one deferred `CONTROL_REPLY` with the original `request_id` and status `ok` (with a structured `result` object) or `error`.
- **`session_ends` (`CALIPER_NET_CAP_SESSION_ENDS`)** adds the `end` field and the state `lost` to the run list. A hub sends both only to a viewer that announces the capability.
- **`finished_runs` (`CALIPER_NET_CAP_FINISHED_RUNS`):** Adds run state `finished` to CONTROLS. A producer or hub sends `paused` to a peer without this capability. The wire minor version does not change.
- **`session_control` (`CALIPER_NET_CAP_SESSION_CONTROL`):** Adds the key `control` to CONTROLS, which states the [control setting of the session](run-control-messages.md#control-permissions). A producer or hub sends no such key to a peer without this capability. The wire minor version does not change.
- **`session_capabilities` (`CALIPER_NET_CAP_SESSION_CAPABILITIES`):** Only a hub announces it, in its WELCOME. The hub then takes the message `sessions` from a producer when the programs of its session [start or end](connection-messages.md#capability-change). A producer does not send it to a hub without this capability, because an earlier hub closes the connection. The capabilities of the session then stay as HELLO stated them. The wire minor version does not change.
- **`eval_full_occlude` (`CALIPER_NET_CAP_EVAL_FULL_OCCLUDE`):** Adds occlusion to an instrument-owned full `run.eval` reply. The viewer and producer both announce this capability with `controls` and `interpretation`. The producer must have a sender and active model service that support the request.

A direct producer includes the capability in WELCOME and SESSIONS when the viewer announces it in HELLO with both prerequisites.
An upstream producer includes it in HELLO and checks the hub's WELCOME.
Through a hub, the viewer checks the hub's WELCOME and the selected live producer's SESSIONS entry.
The hub checks both peers before it forwards the request.
Each negotiation applies to one connection. A new connection can negotiate support after the model service starts.
A producer refuses a full occlusion request if support is absent from the negotiation or the active model service.

On a connection with `eval_full_occlude`, the producer and the hub identify a failed full occlusion CONTROL by its metadata.
The op is `interpret` and the method is `run.eval`. The parameters have `reply = "full"` and an `expand` object with an `occlude` member.
For this decode error, the producer or hub sends ERROR with `in_reply_to` set to CONTROL and the valid nonzero `request_id`.
If the request ID is absent or invalid, the producer or hub closes that connection.
A hub uses the producer's request ID to complete the corresponding full occlusion request with the viewer's original ID.

A full occlusion request has `key`, `eval_id`, `reply = "full"`, and one input of shape `[1, C, H, W]`.
Its `expand` object has one `occlude` member with `size`, `stride`, and `fill`.
The optional `tag` uses the existing range of 0 through 16,777,215. `parent_eval_id` and affine expansion require a scores reply.
The existing row and element limits apply. The request uses the existing CONTROL, input payload and wire minor version.

The model service evaluates the original image and the occlusion batch at one checkpoint. Both passes use the same model weights.
It puts the `occlusion` table in the same instrument evaluation frame as the full result.
The first row gives the scores for the original image. The other rows follow the square origins in row order.
Each row has the tag, the evaluated step and the class log probabilities. The step is `-1` when it is absent.

<!-- BEGIN checked wire_protocol control-limits -->
| Constant | Value | Meaning |
|---|---|---|
| `CALIPER_NET_PARAM_TEXT_MAX` | 4,096 | UTF-8 bytes of a free-text parameter value |
| `CALIPER_NET_INTERPRET_MAX_BYTES` | 262,144 | Serialized JSON byte limit for an `interpretation` request or `result` object |
| `CALIPER_NET_INTERPRET_STRING_MAX` | 4,096 | UTF-8 bytes of any string inside an `interpretation` payload |
<!-- END checked wire_protocol control-limits -->

## Audio Views

The capability `audio` (`CALIPER_NET_CAP_AUDIO`) adds live view kind `9` (`CALIPER_NET_KIND_AUDIO`) for float32 PCM audio clips. Audio stays off by default, and `CALIPER_AUDIO=1` activates it in Caliper Py, native viewers, and the embedded hub of Caliper App. Caliper C++ producers read `CALIPER_AUDIO=1` when `ServeOptions::audio`, `ConnectOptions::audio`, and `Session::enable_audio()` set no override, while standalone `caliper serve` leaves audio off. In browsers, Caliper JS `SocketClient` reads `options.audio` (or query `audio=1` when unset), and the WebAssembly audio gate checks `Module["caliperConfig"]["audio"] === true`. Live audio frames keep wire minor version `1` (`CALIPER_NET_PROTOCOL_MINOR`) and add no new message type IDs. Instead, audio clips travel through the `VIEWS` (`0x0020`) and `SNAPSHOT` (`0x0030`) messages.

A producer announces `audio` in `HELLO` or `WELCOME` only when audio activation is on. A viewer announces `audio` in `HELLO` only when it supports audio reception. The producer and the hub list kind `9` entries in `VIEWS` only for peers that announced `audio`. If a peer without `audio` sends `SUBSCRIBE` for an audio view, the server answers with `ERROR` or `VIEW_REPLY` code `unknown_view`.

### Audio Views Metadata

Each `VIEWS` entry of kind `9` carries the clip sample rate and one float32 sample source. The source uses frames-first layout with two named dimensions, `frame` and `channel`. Valid sample rates lie between `8,000` Hz and `192,000` Hz as a JSON integer, never a boolean. Valid channel counts are `1` for mono and `2` for stereo. The frame count `F` is at least `1`. The byte count `F * C * 4` stays within `CALIPER_NET_RESOURCE_MAX_BYTES`.

Audio views send full PCM data without reduction. A sender can omit `default` or set it to `null` or `{}`. In SUBSCRIBE, omit `data_view` or send an empty object. In VIEW_REQUEST, send `data_view` as an empty object. A nonempty `data_view` fails with `bad_data_view`. All subscribed audio viewers share one upstream subscription on a hub and receive bit-exact PCM data.

<!-- by hand: No declaration specifies the required fields of an audio view. -->
| Key | Type | Rule |
|---|---|---|
| `kind` | integer | `9` (`CALIPER_NET_KIND_AUDIO`) |
| `sample_rate` | integer | Required integer in `8,000` to `192,000` Hz |
| `sources` | array | One object: `{"name": "samples", "dtype": "f32", "dims": [{"name": "frame", "size": F}, {"name": "channel", "size": C}]}` |
| `default` | object or null, optional | The only permitted object is `{}`. |

### Audio Snapshot Payload

Each audio `SNAPSHOT` frame uses kind `9`, an empty `data_view` and a required integer `sample_rate`. If `empty` is true, the frame carries no sections. Otherwise, the raw `f32` section `data` holds interleaved little-endian samples with shape `[F, C]` and byte length `F * C * 4`. A decoder checks `sample_rate` and the payload format, rank, frame and channel bounds, and byte budget. It answers any violation with `bad_request`.

A sender may include optional `stats` with three finite floats `[min, max, rms]` for peak and root-mean-square level display. If `stats` is present and non-empty, a decoder requires exactly three finite numbers and refuses null or non-finite entries. When both peers negotiate `timelines`, a nonempty snapshot also carries a raw `i64` section `stamp` of shape `[2]` for `[step, wall_ns]`.

<!-- by hand: No declaration specifies which fields and sections an audio snapshot requires. -->
| Field or Section | Type | Rule |
|---|---|---|
| `sample_rate` | integer | Required integer in `8,000` to `192,000` Hz |
| `data_view` | object | Empty object `{}` |
| `stats` | array, optional | An empty array or three finite floats `[min, max, rms]` |
| Section `data` | RAW `f32`, `[F, C]` | Only nonempty snapshots carry PCM. Frames precede channels in the shape. `F >= 1`, `C` in `{1, 2}`, byte length `F * C * 4 <= 67,043,328` |
| Section `stamp` | RAW `i64`, `[2]`, optional | `[step, wall_ns]` for a nonempty snapshot when peers negotiate `timelines` |

### Audio Limits

The four audio constants below live in the 3.2 draft block of `sdk/c/include/caliper/live_net.h`. Mono clips hold up to `16,760,832` frames, and stereo clips hold up to `8,380,416` frames. Both bounds keep the raw section within `CALIPER_NET_RESOURCE_MAX_BYTES` (`67,043,328` bytes), which leaves `64` KiB for frame headers and metadata.

<!-- BEGIN checked wire_protocol audio-limits -->
| Constant | Value | Meaning |
|---|---|---|
| `CALIPER_NET_AUDIO_MIN_RATE_HZ` | 8,000 | Minimum valid `sample_rate` in Hz |
| `CALIPER_NET_AUDIO_MAX_RATE_HZ` | 192,000 | Maximum valid `sample_rate` in Hz |
| `CALIPER_NET_AUDIO_MAX_CHANNELS` | 2 | Largest supported channel count (mono or stereo) |
| `CALIPER_NET_AUDIO_MAX_FRAMES` | 16,760,832 | Largest mono frame count within `CALIPER_NET_RESOURCE_MAX_BYTES` |
<!-- END checked wire_protocol audio-limits -->

## Wire Colormaps

The Caliper Net wire protocol supports 16 shared colormaps (`0` through `15`), generated from `tools/colors/shared_colors.json` and listed in `sdk/c/include/caliper/live_net.h` ([Wire Colormaps](wire-protocol.md#wire-colormaps)). Indices `0` through `7` are `viridis`, `magma`, `rdbu`, `greys`, `cividis`, `inferno`, `plasma`, and `turbo`. Indices `8` through `15` are `twilight`, `coolwarm`, `batlow`, `vik`, `roma`, `oslo`, `lajolla`, and `berlin`.

## Golden Frames

The script `gen_v3_2.py` writes frames for `generate.py` in `tests/support/fixtures/wire_v3/v3_2`. Their headers carry minor version 2. HELLO and WELCOME announce `scenes`. VIEWS shows a starting camera, null keys that select scene defaults, timelines and recorded data views. Other examples include the default scene data view and a SESSIONS entry for a recording.

SCENE_UPDATE covers each part and image form, stamps, split updates and piece bundles with their RESOURCE frames. The line fixtures include single-vertex strips (`scene_update_lines_singletons`) and unused vertices (`scene_update_lines_unused`). The points example pairs `scene_update_points_piece` with `resource_scene_points`. SCENE_TRANSFORMS shows a single stamp, a stamp per transform and no stamp. Other fixtures cover SCENE_CLEAR with and without `reset`, and SCENE_CLASSES.

SNAPSHOT examples include stamped, static and empty frames, a bar chart and an audio clip (`audio_snapshot`). SERIES shows one stamp per value, one for all and a decimated series. The fixtures also cover CONTROLS with a stamp, TEXT, each recording message and each CURSOR operation.

PROGRAM examples include geometry, pixels, `program_set_tensor`, `program_set_operator`, `program_params`, `program_params_operator` and removal. Piece examples include both halves, the draw half alone and `program_remove_piece`. PROGRAM_STATE examples include replies, independent reports, `program_state_piece` and `program_state_operator`. The control fixtures cover each form of `intervene`, its CONTROL_REPLY and CONTROLS with `interventions`.

RESOURCE examples include buffers, structures, an empty counted buffer and textures. The files `resource_texture_r8`, `resource_texture_r32` and `resource_texture_wide` cover other formats and an 8,192-texel row. The files `resource_narrow_u8` and `resource_narrow_u16` show narrow elements. The frames `resource_split_0` through `resource_split_2` carry one version. The frames `resource_split_orphan`, `resource_split_short` and `resource_split_differs` are valid alone but fail the sequence rules.

Each codec decodes each frame to the values in its `.json` file and encodes it back to the same bytes. The exception is `scene_update_points_future`, which carries an unknown section. The file `v3_2/invalid/expect.json` gives the reason and close code for each malformed frame and the ERROR code for each invalid message. The file `v3_2/scene_budget.json` lists scene batches with the items that the default budget keeps. Caliper Py and Caliper C++ both send these batches in their tests.

This is `v3_2/scene_update_mesh.bin`: the surface of two triangles over four vertices, colored by their values through viridis on the fixed range −4 to 2.

<!-- output: Hex dump of the golden fixture tests/support/fixtures/wire_v3/v3_2/scene_update_mesh.bin. -->
```text
0000  43 41 4c 57 03 00 02 00 70 00 00 00 c8 01 00 00
0010  48 01 00 00 03 00 00 00 30 00 00 00 18 00 00 00
0020  10 00 00 00 7b 22 63 6f 6c 6f 72 6d 61 70 22 3a
0030  30 2c 22 66 6c 61 67 73 22 3a 30 2c 22 70 61 72
0040  74 22 3a 22 6d 65 73 68 22 2c 22 70 61 74 68 22
0050  3a 22 73 75 72 66 61 63 65 22 2c 22 73 65 63 74
0060  69 6f 6e 73 22 3a 5b 7b 22 64 74 79 70 65 22 3a
0070  30 2c 22 6e 61 6d 65 22 3a 22 70 6f 73 69 74 69
0080  6f 6e 73 22 2c 22 73 68 61 70 65 22 3a 5b 34 2c
0090  33 5d 7d 2c 7b 22 64 74 79 70 65 22 3a 34 2c 22
00a0  6e 61 6d 65 22 3a 22 69 6e 64 69 63 65 73 22 2c
00b0  22 73 68 61 70 65 22 3a 5b 32 2c 33 5d 7d 2c 7b
00c0  22 64 74 79 70 65 22 3a 30 2c 22 6e 61 6d 65 22
00d0  3a 22 76 61 6c 75 65 73 22 2c 22 73 68 61 70 65
00e0  22 3a 5b 34 5d 7d 5d 2c 22 73 65 71 22 3a 33 39
00f0  2c 22 73 74 61 6d 70 5f 6e 73 22 3a 38 31 32 33
0100  34 35 36 37 38 39 33 36 32 33 2c 22 73 74 61 74
0110  73 22 3a 5b 2d 31 2e 35 2c 31 2e 30 2c 2d 31 2e
0120  30 2c 31 2e 30 2c 2d 31 2e 30 2c 31 2e 30 2c 2d
0130  30 2e 37 35 2c 30 2e 35 5d 2c 22 73 75 62 22 3a
0140  32 2c 22 76 69 65 77 22 3a 22 6c 61 6e 64 73 63
0150  61 70 65 22 2c 22 76 6d 61 78 22 3a 32 2e 30 2c
0160  22 76 6d 69 6e 22 3a 2d 34 2e 30 7d 00 00 00 00
0170  00 00 80 bf 00 00 80 bf 00 00 40 bf 00 00 80 3f
0180  00 00 80 bf 00 00 80 be 00 00 80 bf 00 00 80 3f
0190  00 00 00 3e 00 00 80 3f 00 00 80 3f 00 00 00 3f
01a0  00 00 00 00 01 00 00 00 02 00 00 00 01 00 00 00
01b0  03 00 00 00 02 00 00 00 00 00 c0 bf 00 00 00 bf
01c0  00 00 80 3e 00 00 80 3f
```

<!-- BEGIN generated wire_protocol mesh -->
| Offset | Bytes | Field | Value |
|---|---|---|---|
| 0 | `43 41 4c 57` | `magic` | CALW |
| 4 | `03 00` | `major` | 3 |
| 6 | `02 00` | `minor` | 2 |
| 8 | `70 00` | `type` | 0x0070, scene_update |
| 10 | `00 00` | `flags` | 0 |
| 12 | `c8 01 00 00` | `frame_len` | 456 |
| 16 | `48 01 00 00` | `meta_len` | 328 |
| 20 | `03 00` | `section_count` | 3 |
| 22 | `00 00` | `reserved` | 0 |
| 24 | `30 00 00 00 18 00 00 00 10 00 00 00` | `section_len` | 48 positions, 24 indices, 16 values |
| 36 | `7b … 7d` | `metadata` | 328 bytes to offset 364, then 4 bytes of padding |
| 368 | `00 00 80 bf …` | `positions f32 (4, 3)` | (-1.0, -1.0, -0.75), (1.0, -1.0, -0.25), (-1.0, 1.0, 0.125), (1.0, 1.0, 0.5) |
| 416 | `00 00 00 00 …` | `indices i32 (2, 3)` | (0, 1, 2), (1, 3, 2) |
| 440 | `00 00 c0 bf …` | `values f32 (4,)` | -1.5, -0.5, 0.25, 1.0 |
<!-- END generated wire_protocol mesh -->

The metadata, in canonical form:

<!-- output: Caliper Net 3.2 decoder, SCENE_UPDATE mesh frame metadata -->
```json
{"colormap":0,"flags":0,"part":"mesh","path":"surface","sections":[{"dtype":0,"name":"positions","shape":[4,3]},{"dtype":4,"name":"indices","shape":[2,3]},{"dtype":0,"name":"values","shape":[4]}],"seq":39,"stamp_ns":81234567893623,"stats":[-1.5,1.0,-1.0,1.0,-1.0,1.0,-0.75,0.5],"sub":2,"view":"landscape","vmax":2.0,"vmin":-4.0}
```
