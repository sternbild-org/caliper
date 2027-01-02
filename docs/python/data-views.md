---
kind: concept
---

# Data Views

A data view lets each viewer select a slice, projection, or reduction of a tensor. The data view request supports heatmaps, images, points, series, and histograms. As a result, large tensors stay small on the wire and clear on screen.

```mermaid
flowchart TB
    viewer["Viewer"] -->|request| index["Index"]
    subgraph producer["Producer"]
        index -->|selected data| reduce["Reduction"]
        reduce -->|reduced data| budget["Budget"]
        budget -->|pooled cells| tile["Mosaic"]
    end
    tile -->|snapshot with resolved data view| viewer
```

The producer applies the index, reduces the data, and applies the budget before it assembles a mosaic.

## View Kinds

The table lists common view calls and the views they produce. One call can produce more than one kind of view.

<!-- by hand: The docstring of show() in sdk/python/caliper/_stream_calls.py names the two view kinds. -->
| Call | View Kind | Visual Representation | Typical Data |
|---|---|---|---|
| `caliper.show()` | Heatmap or Image | A heatmap shows a 2-D pseudocolor grid or tiled mosaic with a colorbar. An image shows an equal-aspect RGBA frame (`(H, W, 3/4)` or `(3/4, H, W)`). | Heatmaps show weight matrices, filter grids, attention maps and feature maps. Use the image view for input images, rendered frames and visual reconstructions. |
| `caliper.points()` | Points | Interactive 2-D plane or 3-D point cloud colored by class or scalar | Hidden-layer embeddings, latent projections |
| `caliper.series()` | Series | Append-only curve over step index with retained history | Loss, accuracy, learning rate, scalar metrics |
| `caliper.histogram()` | Histogram | Distribution bars over value ranges | Weight, activation, and gradient distributions |
| `caliper.scene()` | Scene | 2-D or 3-D entity tree of points, lines, arrows, boxes, meshes, cameras, images, depth maps, and segmentations | Model graphs, spatial geometry, camera rigs |

Use `caliper.watch()` to monitor the whole model during training or inference. It can combine grouped tensor views, the `model` scene and the `loss` and `lr` series.

Heatmaps and images share the `caliper.show()` entry point. Without `dims` or `data_view`, `show` checks the shape of a three-dimensional tensor. It treats a final axis of size 3 or 4 as color if the dtype is `uint8` or the first axis has a size other than 1, 3, or 4. Otherwise a first axis of size 3 or 4 selects a channel-first image. For other three-dimensional inputs, `show` draws a single channel as a heatmap and multiple channels as a mosaic.

With `dims` or `data_view`, `show` selects a heatmap if every axis has a dimension name. Without `dims`, it supplies a name for every axis. For an image, omit the color axis from `dims`.

A `caliper.watch(model, optimizer)` call builds composite views automatically. It publishes the `loss` and `lr` series and draws each watched module as a box inside the `model` scene. It also creates optional grouped `weights`, `activations`, and `gradients` views that switch layers through source pickers.

## Data View Components

A data view decides which tensor elements travel, while the live view kind decides how the viewer draws them. The idea matches a tensor view in PyTorch or a logical view in a database.

The [data view object](../reference/data-view-messages.md#data-view-object) has optional keys. The message schema leaves their types open. When the producer resolves a request, it checks the values that apply to the view kind.

<!-- BEGIN checked wire_protocol fields subscribe.data_view -->
| Key | Type | Meaning |
|---|---|---|
| `source` | any, optional | The name of one tensor that the view offers, with named dimensions and sizes. |
| `index` | any, optional | An integer selects one position and drops the dimension. A range of `[start, stop]` or `[start, stop, step]` keeps it. |
| `reduce` | any, optional | The device removes each named dimension with `mean`, `sum`, `max`, `min` or `norm`. |
| `tile` | any, optional | The name of a heatmap dimension to display as a mosaic of tiles in a 2-D grid. |
| `budget` | any, optional | Size limits for the payload. Examples include `max_extent` for a heatmap and `max_points` for points. |
| `entities` | any, optional | The `include` and `exclude` lists of the [default scene data view](../reference/wire-protocol-3-2.md#scene-data-view). |
<!-- END checked wire_protocol fields subscribe.data_view -->

The resolved data view is the full dictionary that the producer returns after it fills in the defaults.

## Interactive Slicing and Reduction

A producer exposes interactive controls when it names tensor dimensions with `dims=`, such as `("layer", "sequence", "head", "query", "key")`, or offers multiple named sources through `caliper.offer()` and `caliper.watch()`. The stream advertises every source, dimension name, and dimension size in `VIEWS`. Each viewer builds interactive source and dimension pickers from that metadata.

A viewer request can select one source, slice or stride any dimension, reduce dimensions away, tile one extra dimension as a mosaic, and adjust the extent or point budget. The producer uses this order.

1. Select the source tensor.
2. Apply integer and range indexing in source dimension order.
3. Apply reductions (`mean`, `sum`, `max`, `min`, or `norm`) in dimension order.
4. Apply the budget with pooling or deterministic point sampling by stride.
5. Assemble the mosaic for a tiled heatmap.

The producer keeps deterministic source order across all operations so hovered coordinates, pan ranges, and linked item indices match the original tensor rows and columns. If a request does not fit the live view kind, the producer refuses it with `bad_data_view`. For example, three untiled dimensions do not fit a heatmap, so the prior data view stays active. An accepted data view reply and the corresponding view snapshots include the resolved data view.

## Subscriptions and Defaults

Each network subscription owns an independent data view. Two viewers or two notebook widgets can inspect different layers, heads, or reductions of the same view at the same time. The producer deduplicates identical resolved data views and computes each distinct view once per snapshot. A source that no active route selects performs no tensor work.

A script defines the default data view with the `data_view=` argument or with `caliper.set_data_view()`. Local shared-memory sessions and in-process windows draw that default, and every new network subscription starts from it. Even a plain view without explicit `dims=` exposes one default source named `data` over the network, which lets viewers zoom into a sub-range or request a smaller pooling budget.

## Rate and Budget

Sampling in time and data views divide transmission cost along two axes. The per-view rate limit controls how often snapshots run. Data views and budgets control how many bytes travel in each snapshot. Full call signatures and rules are in [Data View Calls](data-view-calls.md).
