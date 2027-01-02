---
kind: reference
figure: none
---

# Data View Calls

The data view arguments and calls let a producer and its viewers choose which part of a tensor travels.

## Data Views

A data view decides which data of a tensor travels. It is a slice, selection, projection or aggregation that the producer computes. [Data Views](data-views.md) explains the idea, and [Data View Messages](../reference/data-view-messages.md#data-views) defines the Caliper Net wire-protocol rules. A view offers data views when its tensors have named dimensions:

<!-- fragment: Supply the omitted arguments, tensor sources and model for these call signatures. -->
```python
caliper.show(t, name="tensor", ..., *, dims=None, data_view=None)
caliper.points(z, labels=None, name="points", ..., *, dims=None, data_view=None)
caliper.histogram(t, name="histogram", ..., *, dims=None, data_view=None)
caliper.offer(name, sources, kind="heatmap", dims=None, *, data_view=None, rate=None, items=None, **options)
caliper.watch(model, ..., groups=True)       # the grouped views of watch
```

<!-- BEGIN checked interfaces data view arguments -->
| Argument | Type | Default | Meaning |
|---|---|---|---|
| `dims` | sequence of `str` or `None` | `None` | One unique name for each dimension of the tensor (not a bare `str`), 1 to 63 bytes each, at most 8. An image names every dimension but the color one (the rule of [`show`][caliper.show] says which one it is). Points name every dimension but the last, which holds the 2 or 3 coordinates, and end with the point dimension. With `data_view` and no `dims`, the names are `dim0`, `dim1`, ... |
| `data_view` | `dict` or `None` | `None` | The default data view of the view, in the form below |
<!-- END checked interfaces data view arguments -->

A call with neither argument keeps the layouts of `show`, `points` and `histogram`. With either argument, the view has one source, the tensor of the call, named after the view.

For heatmaps, images and points without an explicit index, the producer selects index 0 on excess leading dimensions. It skips dimensions that the data view reduces or tiles. Histograms need no automatic index.

An invalid default for a known source can raise `DataViewError` at registration. If a data view no longer fits, the producer tries the registered default and then an automatic one. It can issue a warning when it uses a default.

A data view is a dict in which every field is optional:

<!-- by hand: _MEMBERS in _dataview_request.py omits budget. The parser handles it separately and declares no complete field list. -->
| Field | Form | Meaning |
|---|---|---|
| `source` | `str` | The source to read |
| `index` | `{"<dim>": i}`, `{"<dim>": [start, stop]}` or `{"<dim>": [start, stop, step]}` | An integer selects one position and drops the dimension. A range keeps the dimension |
| `reduce` | `{"<dim>": op}`, with `op` one of `"mean"`, `"sum"`, `"max"`, `"min"` and `"norm"` | Reduces over the dimension and removes it. `"norm"` is the square root of the sum of squares |
| `tile` | `"<dim>"` | Heatmaps only: lays out a kept dimension as a mosaic of cells |
| `budget` | `{"max_extent": n, "pool": op, "max_points": n, "max_backfill": n}` | `max_extent` caps heatmap and image extent (default 512, limit 4096). `pool` chooses heatmap pooling (`"mean"` by default, `"max"`, or `"min"`), while images always use mean. `max_points` caps points (default 100,000, limit 1,000,000). `max_backfill` caps series backfill (0 or more, default producer retention). |

Indices count from 0, and a negative index counts from the end, as in Python. A field that a request names replaces the field of the default as a whole. `budget` is the exception, because its keys are taken one by one. Thus `{}` is the default and `{"index": {}}` is the default without its indexing.

The remaining dimensions must fit the live view: two for a heatmap (three with `tile`) or an image, one for points (the point dimension), and any number for a histogram. The producer refuses `max_extent` or `max_points` values under 1 and `max_backfill` values under 0. It clamps values above the limit or producer retention.

The producer applies the index and reduces dimensions in source order. It applies the budget before it assembles the mosaic. The Python snapshot plan applies the data view on the device of the tensor, for a local session and for the network route. Pooling covers each cell with the window of the adaptive pooling of torch. Points are sampled with a stride, point i being position floor(i × count / size), so the sample stays the same while the size does. The automatic color range of a heatmap follows the rule of [`stats`](../reference/data-messages.md#snapshot). Thus a zoom keeps the colors.

A data view that breaks a rule is refused with the error `bad_data_view` (`DataViewError` in Python), and the view keeps the data view it had. The same happens to a data view whose payload would not fit one frame of the protocol, such as a heatmap or image of 4096 by 4096. Its message names the largest `max_extent` that fits.

**Default and subscriptions.** The default data view of the view is what the window and the live session draw. It is also where the subscription of a viewer starts. Each subscription of a viewer, such as a widget or a browser tab, has its own data view and changes it with a request over the stream. Thus two viewers can show different heads of one view at once.

The producer computes each distinct data view once per snapshot for every subscription that shares it. A source that no route needs costs nothing. A subscription whose data view no longer fits, because the sizes of the source changed, receives no snapshots until it fits again. Nothing raises in the training loop. A default that no longer fits falls back to the default that the view was registered with, then to the one that the rule above gives, with a `RuntimeWarning`.

::: caliper.data_view

::: caliper.set_data_view

::: caliper.offer

::: caliper.update

::: caliper.DataViewError

Over a server, a view called without `dims` or `data_view` offers one source named `data` over its payload. A heatmap or image has the dimensions `row` and `col`, points have `point`, and a histogram has none. A viewer can range or pool the source, which is how it zooms in on a plain heatmap. The default is the whole payload within the budget.

<!-- fragment: Supply a five-dimensional attention tensor and the widget for its view. -->
```python
caliper.show(attention, "attention", dims=("layer", "sequence", "head", "query", "key"),
             data_view={"index": {"layer": 1, "sequence": 0, "head": 0}})
widget.data_view = {"index": {"layer": 0, "sequence": 0}, "reduce": {"head": "max"}}
caliper.set_data_view("attention", {"index": {"layer": 0, "sequence": 2, "head": 1}})
```
