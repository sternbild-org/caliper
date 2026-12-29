---
kind: reference
---

# Data Messages

This page lists the [Caliper Net](wire-protocol.md) version 3 messages that describe views, carry their data, and report viewer events.

Each message gives the keys of its metadata. Keys marked optional may be absent. The header of every message follows the [frame layout](wire-frames.md#frame-layout). The [message types](wire-protocol.md#message-types) table gives the type id of each message.

## `views`

VIEWS has no section.

<!-- by hand: No schema declares when the view list must include the session key. -->
| Key | Type | Meaning |
|---|---|---|
| `session` | string or null | The session id. Required on a viewer connection, where null means not attached. A producer may omit it on its connection to a hub |
| `views` | array of objects | Every view of the session, at most 256 |

The producer sends the full list again whenever it changes. A change is a view added or removed, or a source that changes its dims. A newer list replaces an unsent older one. Each view object has these keys:

<!-- BEGIN checked wire_protocol fields views.views[] -->
| Key | Type | Meaning |
|---|---|---|
| `id` | integer | The producer never reuses an unsigned view ID in the same session. If the producer creates the view again with the same name, it assigns a new ID. |
| `name` | string | A name of 1 to 63 bytes, unique in the session. |
| `kind` | integer | The [view kind](#view-kinds) on the wire. |
| `sources` | array | The [source objects](data-view-messages.md#view-sources) for this view. A series has no sources. |
| `default` | object or null, optional | The default data view. If the key is absent, the default is `{}`. |
| `items` | string or null, optional | Since 3.1. The [item space](linked-selection-messages.md#item-spaces) that the absolute index of a series addresses. |
| `sample_rate` | integer or null, optional | Since [3.2](wire-protocol-3-2.md#audio-views-metadata). Audio requires the sample rate in hertz. |
| `recorded` | array or null, optional | Since [3.2](wire-protocol-3-2.md#recording-messages). A list of at most 64 resolved data views. |
| `scene` | any, optional | Since [3.2](wire-protocol-3-2.md#scene-kind). The schema leaves the type open. A scene uses an object for the initial view. |
<!-- END checked wire_protocol fields views.views[] -->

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

For the base kinds, SNAPSHOT has a `data` section with the payload for the kind. Only points use a second section, `aux`, as `f32` `(N,)`, one label or value per point. The [Caliper Net 3.2 draft](wire-protocol-3-2.md) also defines snapshots for bar charts with a `colors` section.

<!-- by hand: No schema declares the SNAPSHOT keys and when each is required. -->
| Key | Type | Meaning |
|---|---|---|
| `sub` | integer | The subscription |
| `view` | string | The name of the view |
| `seq` | integer | The snapshot counter of the producer for the view. It grows with every snapshot of the view under any subscription, so a subscription sees it increase with gaps |
| `stamp_ns` | integer | The monotonic clock of the producer in nanoseconds at the call that made the snapshot (Python's `time.monotonic_ns()`) |
| `kind` | integer | The kind of the view |
| `data_view` | object | The resolved data view that produced the snapshot |
| `axes` | array of objects | How the payload maps onto the source, as [Payload Axes](data-view-messages.md#payload-axes) describes. Empty for a histogram |
| `tile` | object, optional | For a tiled heatmap, `{"dim", "rows", "cols"}` |
| `colormap` | integer, optional | Integer ID from 0 to 15 in [Wire Colormaps](wire-protocol.md#wire-colormaps) (the values of `CALIPER_NET_COLORMAP_*`, where 0 is viridis). Heatmaps, and points with continuous values. Default 0 |
| `flags` | integer, optional | The sum of the [snapshot flags](#snapshot-flags). The default is 0. |
| `vmin`, `vmax` | numbers, optional | The fixed ends of the range, for an end whose flag is not set. Default 0 and 1 |
| `stats` | array, optional | At most 64 numbers from the producer, which can compute them on the CPU or on its device, by kind below. A non-finite value is `null` |
| `points_dims` | integer | Points only: 2 or 3, equal to the second dimension of `data` |
| `label_count` | integer | Points only: more than 0 when `aux` holds categorical labels 0 to `label_count` − 1, and 0 when `aux` holds values to colormap |

<!-- by hand: No common declaration specifies the payload shapes and statistics for this subset of snapshot kinds. -->
| Kind | `data` | `stats` |
|---|---|---|
| Heatmap | `f32` `(H, W)` | `[min, max]` of the payload |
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

In Caliper Net 3.1, SERIES has one section, `values`, as `f32` `(M,)` with 1 ≤ M ≤ 262,144.
The [Caliper Net 3.2 draft](wire-protocol-3-2.md) also has examples with a single `stamp`, per-value `stamps` or absolute `indices` for a decimated series.

<!-- by hand: No schema declares the SERIES metadata and its index rules. -->
| Key | Type | Meaning |
|---|---|---|
| `sub` | integer | The subscription |
| `view` | string | The name of the view |
| `start` | integer | The absolute index of the first value: the number of values appended to the series before it |
| `total` | integer | The number of values appended so far. `start` + M ≤ `total` |
| `stamp_ns` | integer | The monotonic clock of the producer at the newest append |

A series travels only as SERIES messages, never as snapshots. On subscribe, the producer first sends the values it retains, the backfill, in as many messages as needed. Then it sends the new values. The x axis of a series is its absolute index. A viewer stores values by index. A message that starts past the end the viewer holds leaves a gap, and a message that overlaps values the viewer holds replaces them. A series view that is re-created gets a new view id, and its indices start at 0 again.

## `event`

EVENT has no section.

<!-- by hand: No common schema declares when EVENT detail must include both space and items. -->
| Key | Type | Meaning |
|---|---|---|
| `view` | string | The name of the view |
| `type` | string | `select`, `pick` or `hover` |
| `detail` | object | What the viewer selected, picked or hovered, by kind as [Events](#events) describes |
| `sub` | integer, optional | The subscription the viewer was drawing |
| `seq` | integer, optional | The `seq` of the snapshot the viewer was showing |
| `data_view` | object, optional | The data view of that snapshot |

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
