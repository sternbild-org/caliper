# Annotations

An annotation marks a value in a panel: a label with a leader line, a threshold line, a highlighted band or a marker on the current item. It is an item of its panel because it binds a value. A legend and a scale bar bind no value, and so they are panel options.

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
| `threshold` | `axis`, `value`, `text` | A line across the plot | The outline of the plane on the data box |
| `band` | `axis`, `range`, `text` | A shaded span | The outline of the slab on the data box |
| `marker` | `at`, `text`, `fields` | A ring at a point | A ring at an item or a pick, always on top |
<!-- END checked schemas annotations -->

Every kind also takes `id`, which is unique in the panel, and the optional key `emphasis`, which is `accent` or `muted`. An annotation uses the annotation color of the theme and never a data color. A threshold or a band in a scene takes the axis `x`, `y` or `z`, and in a 2-D panel `x` or `y`. A key that the kind does not take is `blueprint.unknown_option`, and a missing key is `blueprint.missing_key`. The values `value`, `range` and `at` may be [references](state-and-references.md#reference-places), and `text` is a [bound text](bound-text.md) with its `fields`.

Annotations draw in `series`, `histogram`, 2-D `points` and `scene` panels. Heatmaps and images refuse them with `blueprint.not_built`.

## Legends and Scale Bars

The option `legend` is `auto`, `true` or `false`, with `auto` as the default. A series panel takes all three values. The `heatmap`, `points`, `histogram`, `image` and `scene` panels take `auto` only, and `true` or `false` there is `blueprint.not_built`. The `table`, `text` and `ui` panels refuse `legend` with `blueprint.unknown_option`. The option `scale_bar` works in scene panels. On `points` and `image` panels it is `blueprint.not_built`, and on other panels it is `blueprint.unknown_option`.

## Label Placement

One placement function without a window places the labels of annotations and the item labels of a scene. It takes rectangles and gives rectangles, thus the same input always gives the same placement. In 2-D panels it places labels at a pick or a state first, then other annotation labels in blueprint order. In scene panels it places annotation labels nearest first, then program labels, then item labels nearest first.

Each label has eight positions near its anchor and eight at three times the distance. A leader line connects a distant label to its anchor. The first free position inside the panel wins. A label must clear the markers, the text of the view and the labels already in place. If no position is free, a dot stays at the anchor. Move the pointer over the dot to see the name.

In a scene, the labels also clear the marks of visible points in the [label sample](scene-entities.md#label-placement). A point name first tries its last position relative to its anchor. If that position is blocked, the panel tries the other positions in order, near ones first. This keeps the name on the same side of the point as the camera moves.

Scene panels cache up to 8 recent placements. The cache compares the panel rectangle, obstacles and label boxes. Each box includes its anchor, width, height, priority, pin and preferred position. In 2-D panels the function runs on each draw. A panel places at most 512 labels.

The commands do not give the rectangles of the placed labels. `blueprint.get` shows that an annotation exists, and `capture.frame` shows where its label stands. For 2-D panels `panel.render` also shows the label, but offscreen scene renders omit label text.

## Annotation Picking

A label or a marker takes a pick before the data under it. The pick adds a `pick` event with the key `annotation` and the fields of its anchor, and it does not change the selection of the panel. A threshold and a band take no picks.
