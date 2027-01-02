---
kind: reference
---

# Data View Messages

This page lists the [Caliper Net](wire-protocol.md) version 3 messages for data-view requests and the rules for data views.

Each message gives the keys of its metadata. Keys marked optional may be absent. The header of every message follows the [frame layout](wire-frames.md#frame-layout). The [message types](wire-protocol.md#message-types) table gives the type id of each message. All the messages on this page have no section.

## `subscribe`

<!-- BEGIN checked messages keys Subscribe -->
| Key | Type | Meaning |
|---|---|---|
| `sub` | integer (uint32) | Chosen by the viewer. A `sub` that is already open is replaced, as if the viewer unsubscribed first |
| `view` | string | The name of the view |
| `request_id` | integer (uint32) | Chosen by the viewer, echoed by VIEW_REPLY |
| `max_rate` | number, optional | The most messages per second for this subscription. Default 60. The producer treats a value over 240 as 240. It must be positive |
| `data_view` | object, optional | The requested [data view](#data-views). Absent or `{}` means the default of the view |
<!-- END checked messages keys Subscribe -->

The producer answers with VIEW_REPLY. On success, the subscription is open and VIEW_REPLY carries the resolved data view. On failure, VIEW_REPLY carries an error and no subscription exists. A connection holds at most 256 subscriptions, and the producer answers one more with the error `limit`.

For a new or replacement subscription, `caliper.serve()` queues the last snapshot of the same resolved data view after VIEW_REPLY. The snapshot keeps its data, sequence number and time. It uses the new subscription ID and the capabilities of the new viewer. If no such snapshot exists, the subscriber waits for the first publication. A newer snapshot can replace a pending one under [flow control](wire-protocol.md#flow-control).

## `unsubscribe`

<!-- BEGIN checked messages keys Unsubscribe -->
| Key | Type | Meaning |
|---|---|---|
| `sub` | integer (uint32) | The subscription to end. The producer ignores an unknown `sub` |
<!-- END checked messages keys Unsubscribe -->

The producer discards the pending snapshot and series values of the subscription. The last published snapshot stays available after all viewers disconnect. The producer discards it when the source changes shape, the script removes or replaces the view, or the producer closes.

## `view_request`

<!-- BEGIN checked messages keys ViewRequest -->
| Key | Type | Meaning |
|---|---|---|
| `request_id` | integer (uint32) | Chosen by the viewer, echoed by VIEW_REPLY |
| `sub` | integer (uint32) | An open subscription |
| `view` | string | The name of its view |
| `data_view` | object | The new data view |
<!-- END checked messages keys ViewRequest -->

A zoom, a pan at another resolution, or a choice of layer, head or slice is a view request. On success, the subscription switches to the new data view. On failure, it keeps the data view it had. Snapshots made under the old data view may still arrive after the reply. Each snapshot names its data view, so the viewer can tell them apart.

## `view_reply`

<!-- BEGIN checked messages keys ViewReply -->
| Key | Type | Meaning |
|---|---|---|
| `request_id` | integer | The `request_id` of the SUBSCRIBE or VIEW_REQUEST it answers |
| `sub` | integer | The subscription |
| `view` | string | The name of its view |
| `data_view` | object | On success, the resolved data view |
| `error` | object | On failure, `{"code", "message"}`, with a code from the [error codes](wire-protocol.md#error-codes): `unknown_view`, `unknown_subscription`, `bad_data_view`, `limit`, `not_attached`, `bad_request` or `internal` |
<!-- END checked messages keys ViewReply -->

A reply carries exactly one of `data_view` and `error`.

## Data Views

A data view is a slice, selection, projection or aggregation of a source that the producer computes on its device. Only the result travels. A viewer requests a data view with SUBSCRIBE or VIEW_REQUEST. The producer resolves it and answers with the resolved form, and every snapshot names the resolved data view that produced it. The schema is small: it names a source, indexes dimensions, reduces dimensions, and sets a size budget.

### View Sources

Each view in VIEWS lists its sources for the layer, head and slice controls. The Type column gives the JSON type in `registry/messages.toml`. A type of `any` means that the schema leaves the type open. The Meaning column describes how the producer and viewer use each value.

<!-- BEGIN checked wire_protocol fields views.views[].sources[] -->
| Key | Type | Meaning |
|---|---|---|
| `name` | string | A name of 1 to 63 bytes, unique in the view. For example, a layer or parameter can supply a source. |
| `dtype` | any, optional | The display string for the element type of the tensor. Examples are `f32`, `f16`, `bf16`, `f64`, `i64`, `i32`, `i16`, `i8`, `u8` and `bool`. |
| `dims` | array | Up to 8 dimension objects in source order. Each has a `name` of 1 to 63 bytes, unique in the source, and a `size`. Since 3.1, `items` can name the [item space](linked-selection-messages.md#item-spaces) for a dimension. |
<!-- END checked wire_protocol fields views.views[].sources[] -->

A view has at most 64 sources. The dims of an image source end with its height and width, and the RGB or RGBA channels are not a dim. The dims of a points source end with the point dim, and the coordinates are not a dim. A series view has no sources.

### Data View Object

<!-- BEGIN checked wire_protocol fields subscribe.data_view -->
| Key | Type | Meaning |
|---|---|---|
| `source` | any, optional | The name of the source. The default is the first source of the view. |
| `index` | any, optional | An object with one entry per selected dimension. An integer selects one position and drops the dimension. A range of `[start, stop]` or `[start, stop, step]` keeps it. |
| `reduce` | any, optional | An object that assigns `mean`, `sum`, `max`, `min` or `norm` to each dimension to remove. The norm is the square root of the sum of squares. |
| `tile` | any, optional | The name of a heatmap dimension to display as a mosaic of cells. |
| `budget` | any, optional | An object with the size limits for the view kind. The tables below give the base budgets. |
| `entities` | any, optional | Since [3.2](wire-protocol-3-2.md#scene-data-view). The default data view of a scene has an object with an `include` list and an `exclude` list. |
<!-- END checked wire_protocol fields subscribe.data_view -->

An index counts from 0. A negative index or bound counts from the end of the dim, as in Python. In a range, `start` and `stop` may be `null`, which means the start and the end of the dim. The producer clamps the bounds to the dim, and `step` is at least 1.

<!-- BEGIN checked messages budgets -->
| Budget Key | Kinds | Default | Limit | Meaning |
|---|---|---|---|---|
| `max_extent` | Heatmap, image | 512 | 4,096 | The most payload rows and the most payload columns |
| `max_points` | Points | 100,000 | 1,000,000 | The most points in the payload |
<!-- END checked messages budgets -->

<!-- by hand: No common declaration gives the default pool and the backfill rule for a series. -->
| Budget Key | Kinds | Default | Limit | Meaning |
|---|---|---|---|---|
| `pool` | Heatmap | `mean` | | How cells pool to meet `max_extent`: `mean`, `max` or `min`. Images always pool by `mean` |
| `max_backfill` | Series | All retained values | The retention of the producer | The most retained values sent on subscribe. 0 sends none |

A budget value under 1 (under 0 for `max_backfill`) is an error. The producer treats a value over the limit as the limit.

### Data View Resolution

The producer resolves a requested data view in these steps:

1. Members the request leaves out come from the `default` of the view. A member in the request replaces the member of the default as a whole. The exception is `budget`. Its keys come one by one from the request, then from the default, then from the two tables above. Thus `{}` means the default of the view, and `{"index": {}}` means the default without its indexing.
2. The source must exist, and every dim named in `index`, `reduce` and `tile` must be one of its dims.
3. An integer index must lie inside its dim, and a range must select at least one position.
4. A dim indexed by an integer cannot be reduced, and the tile dim must be kept.
5. The dims that remain, the **kept dims**, must fit the kind: 2 for a heatmap (3 with `tile`), 2 for an image, 1 for points, and any number for a histogram. A series takes no `index`, `reduce` or `tile`.
6. The payload must not exceed 4096 rows or columns. It must also fit in one SNAPSHOT frame, at most `CALIPER_NET_MAX_FRAME_BYTES`, with room for the largest head a frame may have. Thus the payload is at most 66,060,176 bytes. Only a heatmap or an image, at 4 bytes a cell, can exceed this, above 16,515,044 cells.

The resolved data view has the same members as a request, with every default filled in:

- `source`.
- `index`, with integers made non-negative and every range written as `[start, stop, step]` with non-negative clamped bounds.
- `reduce`.
- `budget`, with the keys of its kind: `max_extent` and `pool` for a heatmap, `max_extent` for an image, `max_points` for points, and none for a histogram.
- `tile`, when the heatmap tiles.

A series resolves to `{"budget": {"max_backfill": n}}`. If a data view breaks a rule, the producer answers with the error `bad_data_view` and a message that names the rule.

The producer computes the data view on its device in this order. It takes the source and applies `index`. It applies `reduce` one dim at a time in the dim order of the source. It uses the budget to pool heatmaps and images or sample points. A NaN value makes the result of its reduction or of its pooled cell NaN. For tiled heatmaps, the producer pools each cell before it builds the mosaic. Each cell needs at least one pixel per axis, so the mosaic can exceed the requested `max_extent`. Points sample with a stride, so the sample stays the same while the size of the source does not change.

### Payload Axes

`axes` in a snapshot lists the kept dims in payload order, one object each. For a tiled heatmap, the tile dim comes first, then the rows and columns of the cell. For other kinds, the kept dims keep their source order.

<!-- BEGIN checked wire_protocol fields snapshot.axes[] -->
| Key | Type | Meaning |
|---|---|---|
| `dim` | any, optional | The name of the source dimension. |
| `start` | any, optional | The source index of the first selected position. |
| `step` | any, optional | The stride between positions. Position p has source index `start + p × step`. |
| `count` | any, optional | The number of selected positions. |
| `size` | any, optional | The payload extent along this axis. For the tile axis, this is the number of cells. |
<!-- END checked wire_protocol fields snapshot.axes[] -->

Payload index i stands for the selected positions from `floor(i × count / size)` up to, but not including, `ceil((i + 1) × count / size)`. A pooled axis aggregates those positions, and a sampled axis (the point dim) takes the first of them. This is the rule of the adaptive pooling of torch, so a viewer can map a hovered texel or a picked point back to source indices.

A tiled heatmap of C cells has `cols = ceil(sqrt(C))` and `rows = ceil(C / cols)`. Each cell pools to `min(H, max(1, floor(max_extent / rows)))` rows and `min(W, max(1, floor(max_extent / cols)))` columns. Cell t is at row `t div cols` and column `t mod cols`, and the cells left over hold NaN. This is the channel mosaic of `caliper.show()`.

### Data View Kinds

The table lists the base kinds. The [view kinds](data-messages.md#view-kinds) for the Caliper Net 3.2 draft include scenes, text, bars and audio.

<!-- BEGIN checked messages kinds -->
| Kind | Id | Kept Dims | Payload | Budget |
|---|---|---|---|---|
| Heatmap | 1 | 2 (rows, columns), or 3 with `tile` | `f32` `(H, W)` after pooling | `max_extent`, `pool` |
| Image | 2 | 2 (height, width) | `u8` `(H, W, 4)` after mean pooling | `max_extent` |
| Points | 3 | 1 (the point dim) | `f32` `(N, D)` after stride sampling, with `aux` sampled alike | `max_points` |
| Series | 4 | No sources | SERIES messages | `max_backfill` |
| Histogram | 5 | Any | The counts of every element of the result over its range, binned on the device | none |
<!-- END checked messages kinds -->
