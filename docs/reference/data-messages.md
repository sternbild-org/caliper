---
kind: reference
---

# Data Messages

This page lists the [Caliper Net](wire-protocol.md) version 3 messages that describe views, carry their data, and report viewer events.

The Key column lists metadata keys and section names. The Type column identifies each binary section. The sender can omit optional fields. The header of every message follows the [frame layout](wire-frames.md#frame-layout). The [message types](wire-protocol.md#message-types) table gives the type id of each message.

## `views`

VIEWS has no section.

<!-- BEGIN checked messages keys Views -->
| Key | Type | Meaning |
|---|---|---|
| `views` | array of objects | Every view of the session, at most 256 |
| `session` | string or null | The session id. Required on a viewer connection, where null means not attached. A producer may omit it on its connection to a hub |
| `timelines` | array of objects, optional | The timelines of the session. [Since 3.2](wire-protocol-3-2.md#timelines-and-stamps). |
<!-- END checked messages keys Views -->

The producer sends the full list again whenever it changes. A change is a view added or removed, or a source that changes its dims. A newer list replaces an unsent older one. Each view object has these keys:

<!-- by hand: No schema declares the keys and types of a view entry. -->
| Key | Type | Meaning |
|---|---|---|
| `id` | integer | Never reused within the session. A view re-created with the same name gets a new id |
| `name` | string | 1 to 63 bytes, unique in the session |
| `kind` | integer | The [view kind](#view-kinds) on the wire |
| `sources` | array of objects | What the data views of the view can draw from, as [View Sources](data-view-messages.md#view-sources) describes. Empty for a series |
| `default` | object, optional | The default data view of the view. Absent means `{}` |
| `items` | string, optional | 3.1, series only: the [item space](linked-selection-messages.md#item-spaces) that the absolute index numbers of the series |

When a view disappears from the list or its id changes, the producer ends the subscriptions that named it. A viewer subscribes again if it still wants the view.

### View Kinds

`CaliperNetKind` in `sdk/c/include/caliper/live_net.h` defines the identifiers for the base kinds. The [event table](#events) lists these identifiers with the details for each kind.
The [Caliper Net 3.2 draft](wire-protocol-3-2.md) adds these kinds.

<!-- BEGIN generated messages extensions -->
| Kind | Id |
|---|---|
| Scene | 6 |
| Text | 7 |
| Bars | 8 |
| Audio | 9 |
<!-- END generated messages extensions -->

## `snapshot`

The type and shape of the `data` section depend on the view kind. The table after the fields gives the shapes and statistics for the base kinds.

<!-- BEGIN checked messages keys Snapshot -->
| Key | Type | Meaning |
|---|---|---|
| `sub` | integer | The subscription |
| `view` | string | The name of the view |
| `seq` | integer | The snapshot counter of the producer for the view. It grows with every snapshot of the view under any subscription, so a subscription sees it increase with gaps |
| `stamp_ns` | integer | The monotonic clock of the producer in nanoseconds at the call that made the snapshot (Python's `time.monotonic_ns()`) |
| `kind` | integer | The kind of the view |
| `data_view` | object | The resolved data view that produced the snapshot |
| `data` | section | The payload for the view kind. An empty snapshot has no sections. |
| `aux` | section, optional | For points, one label or value per point as `f32` with shape `(N,)`. |
| `colormap` | integer, optional | Integer ID from 0 to 15 in [Wire Colormaps](wire-protocol.md#wire-colormaps) (the values of `CALIPER_NET_COLORMAP_*`, where 0 is viridis). Heatmaps, and points with continuous values. Default 0 |
| `flags` | integer, optional | The sum of the [snapshot flags](#snapshot-flags). The default is 0. |
| `vmin` | number, optional | The low end of the range when `CALIPER_NET_SNAP_AUTO_VMIN` is clear. The default is 0. |
| `vmax` | number, optional | The high end of the range when `CALIPER_NET_SNAP_AUTO_VMAX` is clear. The default is 1. |
| `stats` | array, optional | At most 64 numbers from the producer, which can compute them on the CPU or on its device, by kind below. A non-finite value is `null` |
| `axes` | array of objects | How the payload maps onto the source, as [Payload Axes](data-view-messages.md#payload-axes) describes. Empty for a histogram |
| `tile` | object, optional | For a tiled heatmap, `{"dim", "rows", "cols"}` |
| `points_dims` | integer | Points only: 2 or 3, equal to the second dimension of `data` |
| `label_count` | integer | Points only: more than 0 when `aux` holds categorical labels 0 to `label_count` − 1, and 0 when `aux` holds values to colormap |
| `colors` | section, optional | One RGBA color per bar. [Since 3.2](wire-protocol-3-2.md#bar-charts). |
| `labels` | array of strings, optional | One label per bar. [Since 3.2](wire-protocol-3-2.md#bar-charts). |
| `horizontal` | boolean, optional | True for horizontal bars. [Since 3.2](wire-protocol-3-2.md#bar-charts). |
| `static` | boolean, optional | A static snapshot has no stamp. [Since 3.2](wire-protocol-3-2.md#timelines-and-stamps). |
| `stamp` | section, optional | One stamp for the snapshot. [Since 3.2](wire-protocol-3-2.md#timelines-and-stamps). |
| `cursor` | integer, optional | The generation of TIME_STATE that the snapshot answers. [Since 3.2](wire-protocol-3-2.md#recording-messages). |
| `empty` | boolean, optional | True when the snapshot has no sections. [Since 3.2](wire-protocol-3-2.md#recording-messages). |
| `cadence` | object, optional | The cadence of the pass that produced the snapshot. [Since 3.2](wire-protocol-3-2.md#snapshot-cadence). |
| `sample_rate` | integer | Audio snapshots require the sample rate in hertz. [Since 3.2](wire-protocol-3-2.md#audio-snapshot-payload). |
<!-- END checked messages keys Snapshot -->

<!-- by hand: No common declaration specifies the payload shapes and statistics for this subset of snapshot kinds. -->
| Kind | `data` | `stats` |
|---|---|---|
| Heatmap | `f32` `(H, W)` | `[min, max]` of the data before the pool and tile steps |
| Image | `u8` `(H, W, 4)`, RGBA | Empty |
| Points | `f32` `(N, D)`, D = `points_dims` | `[aux min, aux max, x min, x max, y min, y max, z min, z max]` over the points sent. z is 0 for 2-D points |
| Histogram | `f32` `(B,)`, bin counts | `[lo, hi]`, the range the bins cover |

### Snapshot Flags

<!-- BEGIN checked messages flags -->
| Flag | Value | Effect |
|---|---|---|
| `CALIPER_NET_SNAP_AUTO_VMIN` | 1 | The low end of the range is `stats[0]`. |
| `CALIPER_NET_SNAP_AUTO_VMAX` | 2 | The high end of the range is `stats[1]`. |
| `CALIPER_NET_SNAP_RAW` | 4 | Tests draw a heatmap or image at the origin with one texel per pixel. |
<!-- END checked messages flags -->

A viewer draws a range end from `stats` when its flag is set. As in the local live protocol, a non-finite range from `stats` keeps the last finite one, a flat range widens by 0.5 on each side, and a NaN value draws as colormap index 0. Categorical labels draw with the fixed 16-color palette, with label L in color L mod 16. Unlike in that protocol, 2-D points travel as `(N, 2)` and not as `(N, 3)` with padding.

## `series`

In Caliper Net 3.1, SERIES has only the `values` section. The message carries M values.

<!-- BEGIN checked messages keys Series -->
| Key | Type | Meaning |
|---|---|---|
| `sub` | integer | The subscription |
| `view` | string | The name of the view |
| `start` | integer | The absolute index of the first value: the number of values appended to the series before it |
| `total` | integer | The number of values appended so far. `start` + M ≤ `total` |
| `stamp_ns` | integer | The monotonic clock of the producer at the newest append |
| `values` | section | The values as `f32` with shape `(M,)`, where 1 ≤ M ≤ 262,144. |
| `stamp` | section, optional | One stamp for all values. [Since 3.2](wire-protocol-3-2.md#timelines-and-stamps). |
| `stamps` | section, optional | One stamp per value in place of `stamp`. [Since 3.2](wire-protocol-3-2.md#timelines-and-stamps). |
| `indices` | section, optional | The absolute index of each value in a decimated series. [Since 3.2](wire-protocol-3-2.md#recording-messages). |
| `decimated` | integer, optional | The bucket size when the message includes `indices`. [Since 3.2](wire-protocol-3-2.md#recording-messages). |
| `cursor` | integer, optional | The generation of TIME_STATE that the series answers. [Since 3.2](wire-protocol-3-2.md#recording-messages). |
| `steps` | section, optional | The step of each value as `i64` with shape `(M,)`. Its presence selects the step axis. |
| `replace_from` | integer, optional | The first step to replace. It occurs with `steps`. |
<!-- END checked messages keys Series -->

A series travels only as SERIES messages, never as snapshots. On subscribe, the producer first sends the values it retains, the backfill, in as many messages as needed. Then it sends the new values. Without `steps`, the x axis is the absolute index, even when the message includes timeline stamps. A viewer stores values by index. A message that starts past the end the viewer holds leaves a gap, and a message that overlaps values the viewer holds replaces them. A series view that is re-created gets a new view id, and its indices start at 0 again.

### Series by Step

A sender uses this form only if the peer announces `series_steps`. The steps are nonnegative signed 64-bit integers in strictly increasing order. The first step is at or above `replace_from`. The cut can precede the first retained step if the sender lost samples. The message carries no wall time, stamp sections or decimated indices. The monotonic clock `stamp_ns` keeps its meaning.

An update occupies consecutive append positions. Each part repeats `replace_from` and the final `total`. The next part starts at `start` plus M. Keep the previous line until `start` plus M equals `total`. Then remove all samples at or above `replace_from` and add the complete update. Apply this rule even if the count stays the same or a producer restarts in the same session.

For example, after steps 2 and 17, step 9 removes 17. A new 17 gives the line 2, 9, 17. Another 9 removes both 9 and 17. A peer without `series_steps` receives appends by index. If it announces `timelines`, the stamp gives the step and marks the time absent.

## `event`

EVENT has no section.

<!-- BEGIN checked messages keys Event -->
| Key | Type | Meaning |
|---|---|---|
| `view` | string | The name of the view |
| `type` | string | `select`, `pick` or `hover` |
| `detail` | object | What the viewer selected, picked or hovered, by kind as [Events](#events) describes |
| `sub` | integer, optional | The subscription the viewer was drawing |
| `seq` | integer, optional | The `seq` of the snapshot the viewer was showing |
| `data_view` | object, optional | The data view of that snapshot |
<!-- END checked messages keys Event -->

## Events

An EVENT reports what a person did in a viewer: a selection, a pick or a hover. Python code in the producer reads events. Events carry data. They can trigger registered callbacks on the producer, but they do not carry commands. Caliper Py advertises `events` and queues received events even without a callback.

Coordinates in `detail` are source indices, computed from the [payload axes](data-view-messages.md#payload-axes) of the snapshot. Ranges are half-open, `[start, stop]`.

<!-- BEGIN checked messages kinds -->
| Kind | Id | `pick` and `hover` Detail | `select` Detail |
|---|---|---|---|
| Heatmap | 1 | `row`, `col`: source indices of the first position of the cell. `tile`: the source index of the tile dim, for a tiled heatmap. `value`, optional: the payload value | `rows`, `cols`: `[start, stop]` ranges of source indices. `tile` as for pick |
| Image | 2 | `row`, `col` as for a heatmap | `rows`, `cols` as for a heatmap |
| Points | 3 | `index`: the index of the point in the sent sample. `row_id`: its source index along the point dim | `indices`: indices in the sent sample. `row_ids`: their source indices, in the same order. At most 32,768 each. A viewer that cuts a larger selection sets `truncated` true |
| Series | 4 | `step`: the absolute index. `value`, optional | `steps`: a `[start, stop]` range of absolute indices |
| Histogram | 5 | `bin`: the bin index. `lo`, `hi`: the value range of the bin. `count`, optional | `range`: a `[lo, hi]` value range |
<!-- END checked messages kinds -->

A `select` whose `detail` is `{}` clears the selection. A viewer sends at most 30 hover events per second per view, and it drops a hover and does not queue it. The producer keeps at most 256 unread events per open connection. When a connection closes, its unread events move into one shared queue of 256 events. A full queue drops its oldest event by arrival order.

In 3.1, the `detail` of a `select` also carries `space` and `items` when the viewer selects on an axis with an item space. [Selection Flow](linked-selection-messages.md#selection-flow) describes them.
