# Annotations

An annotation marks a value in a panel. It can be a label with a leader line, a threshold line, a highlighted band or a marker on the current item. It is an item of its panel because it binds a value. A legend and a scale bar bind no value, and so they are panel options.

## Annotation Table

Each annotation is a table in the array `panel.annotation`. A panel holds at most 64 annotations. The commands `annotation.set` and `annotation.remove` edit one, and `panel.create` and `panel.patch` also take the array.

<!-- fragment: Supply the blueprint, its panel, and the window and state references for these annotations. -->
```toml
[[panel.annotation]]
id = "window"
kind = "band"
axis = "x"
range = { state = "window" }
text = "Window"

[[panel.annotation]]
id = "picked"
kind = "marker"
at = { selection = "world", entity = "terrain" }
text = "Token {token:d}"
fields = { token = { state = "token" } }
```

<!-- BEGIN checked schemas annotations -->
| Kind | Keys | 2-D Panel | Scene Panel |
|---|---|---|---|
| `label` | `at`, `text`, `fields`, `leader` | A text at a point in data units | A text at a point, at an item `{ entity, index }` or at a pick |
| `threshold` | `axis`, `value`, `text`, `fields` | A line across the plot | The outline of the plane on the data box |
| `band` | `axis`, `range`, `text`, `fields` | A shaded span | The outline of the slab on the data box |
| `marker` | `at`, `text`, `fields` | A ring at a point | A ring at an item or a pick, always on top |
<!-- END checked schemas annotations -->

Every kind also takes `id`, which is unique in the panel, and the optional key `emphasis`, which is `accent` or `muted`. An annotation uses the annotation color of the theme and never a data color. A threshold or a band in a scene takes the axis `x`, `y` or `z`, and in a 2-D panel `x` or `y`. A key that the kind does not take is `blueprint.unknown_option`, and a missing key is `blueprint.missing_key`. The values `value`, `range` and `at` may be [references](state-and-references.md#reference-places), and `text` is a [bound text](bound-text.md) with its `fields`.

Annotations draw in `series`, `histogram`, 2-D `points` and `scene` panels. Heatmaps and images refuse them with `blueprint.not_built`, and `table` and `text` panels refuse them with `blueprint.unknown_option`. 3-D `points` and `ui` panels pass validation but do not draw annotations.

## Legends and Scale Bars

The option `legend` is `auto`, `true` or `false`, with `auto` as the default. A series panel takes all three values. The `heatmap`, `points`, `histogram`, `image` and `scene` panels take `auto` only, and `true` or `false` there is `blueprint.not_built`. The `table`, `text` and `ui` panels refuse `legend` with `blueprint.unknown_option`. The option `scale_bar` works in scene panels. On `points` and `image` panels it is `blueprint.not_built`, and on other panels it is `blueprint.unknown_option`.

## Label Placement

One placement function without a window places the labels of annotations and the item labels of a scene. It takes rectangles and gives rectangles, thus the same input always gives the same placement. In 2-D panels it places labels at a pick or a state first, then other annotation labels in blueprint order. In scene panels it places annotation labels nearest first, then program labels, then item labels nearest first.

For each label it tries eight positions around the anchor, then the same eight at three times the distance with a leader line. It takes the first position that overlaps no placed label and no marker and stays inside the panel. A label with no free position shows only its anchor dot, and a hover shows its text.

Scene panels cache up to 8 recent placements and run the function again when the panel rectangle, any obstacle or any label box changes. The cache compares the anchor, width, height, priority and pinned state of each label. New text of the same size does not run the function again. In 2-D panels the function runs on each draw. A panel places at most 512 labels.

The commands do not give the rectangles of the placed labels. `blueprint.get` shows that an annotation exists, and `capture.frame` shows where its label stands. For 2-D panels `panel.render` also shows the label, but offscreen scene renders omit label text.

## Annotation Picking

A label or a marker takes a pick before the data under it. The pick adds a `pick` event with the key `annotation` and the fields of its anchor, and it does not change the selection of the panel. A threshold and a band take no picks.
