---
kind: reference
figure: none
---

# Scene Calls

`caliper::Scene` logs 3-D and 2-D entity hierarchies over the Caliper Net wire protocol 3.2 in piece form ([Caliper Net 3.2](../reference/wire-protocol-3-2.md#piece-form)). Scenes travel on network transports (`serve()` and `connect()`) and retain state for late subscribers.

## Scene Creation and Inspection

```cpp
Scene scene(const std::string& name = "scene", const SceneOptions& opts = {});
Scene scene(const std::string& name, bool is_3d);
```

Both overloads exist on `Session` and as free functions on `default_session()`. A call that names a non-scene view throws `std::invalid_argument`.

The fields of `SceneOptions` configure a scene.

<!-- BEGIN checked interfaces fields SceneOptions -->
| Field | Type | Default | Purpose |
|---|---|---|---|
| `is_3d` | `bool` | `true` | `true` for 3-D scenes, `false` for 2-D scenes |
| `up` | `std::string` | `empty` | Up axis (`"+y"` for 3-D and `"-y"` for 2-D when empty) |
| `units` | `std::string` | `"m"` | Scale-bar unit string |
| `rate_hz` | `std::optional<double>` | `unset` | Default batch rate limit in Hz (defaults to `60.0`) |
| `view_camera_json` | `std::string` | `empty` | JSON object for the initial camera pose |
<!-- END checked interfaces fields SceneOptions -->

`Scene` provides `name()`, `is_3d()`, `watched()` (`true` while at least one viewer subscribes), and `explicit operator bool()`.

## Geometry Primitives

Each method logs one part at entity `path` (empty string targets the scene root) and packs 3.2 piece resources split at 8 MiB. It returns `true` when accepted, or `false` if dropped by rate limit or removed scene. It throws `std::invalid_argument` when the part has more rows, more labels or more pixels on a side than a batch can hold, when it adds an entity or a batch above the maximum of a scene, or when a resource of the part is above the byte limit of a resource ([Limits](../reference/wire-protocol-3-2.md#limits)). The budget of the default data view samples more than 100,000 points or segments by stride, with all arrays of the batch alike ([Scene Data View](../reference/wire-protocol-3-2.md#scene-data-view)). The other parts travel whole:

```cpp
bool Scene::boxes(const std::string& path, const TensorView& centers,
                  const TensorView& half_sizes, const SceneBoxesOptions& opts = {});
bool Scene::points(const std::string& path, const TensorView& positions,
                   const ScenePointsOptions& opts = {});
bool Scene::lines(const std::string& path, const TensorView& positions,
                  const SceneLinesOptions& opts = {});
bool Scene::arrows(const std::string& path, const TensorView& origins,
                   const TensorView& vectors, const SceneArrowsOptions& opts = {});
bool Scene::mesh(const std::string& path, const TensorView& positions,
                 const SceneMeshOptions& opts = {});
bool Scene::image(const std::string& path, const TensorView& pixels,
                  const SceneImageOptions& opts = {});
bool Scene::depth(const std::string& path, const TensorView& pixels,
                  const SceneDepthOptions& opts = {});
bool Scene::segmentation(const std::string& path, const TensorView& pixels,
                         const SceneSegmentationOptions& opts = {});
```

Static batches (`is_static = true`) bypass rate limits, use no interval of a live batch, and persist across non-static clears. The step that ends in a hold of the run takes one batch of each part at any rate.

Each method checks the shapes, the counts and the options of its arguments before the rate limit, thus a wrong call throws at any rate. The check of the strip lengths reads a tensor, and it runs only for a call that the limit accepts. A call that throws does not use the interval of the limit.

<!-- BEGIN generated interfaces group SceneBoxesOptions SceneSegmentationOptions -->
| Struct | Field | Type | Default |
|---|---|---|---|
| `SceneBoxesOptions` | `rotations` | `std::optional<TensorView>` | `unset` |
| `SceneBoxesOptions` | `colors` | `std::optional<TensorView>` | `unset` |
| `SceneBoxesOptions` | `color` | `std::optional<std::array<uint8_t, 4>>` | `unset` |
| `SceneBoxesOptions` | `class_ids` | `std::optional<TensorView>` | `unset` |
| `SceneBoxesOptions` | `labels` | `std::vector<std::string>` | `empty` |
| `SceneBoxesOptions` | `fill` | `bool` | `false` |
| `SceneBoxesOptions` | `width` | `std::optional<double>` | `unset` |
| `SceneBoxesOptions` | `is_static` | `bool` | `false` |
| `SceneBoxesOptions` | `rate_hz` | `std::optional<double>` | `unset` |
| `ScenePointsOptions` | `colors` | `std::optional<TensorView>` | `unset` |
| `ScenePointsOptions` | `values` | `std::optional<TensorView>` | `unset` |
| `ScenePointsOptions` | `class_ids` | `std::optional<TensorView>` | `unset` |
| `ScenePointsOptions` | `radii` | `std::optional<TensorView>` | `unset` |
| `ScenePointsOptions` | `color` | `std::optional<std::array<uint8_t, 4>>` | `unset` |
| `ScenePointsOptions` | `radius` | `std::optional<double>` | `unset` |
| `ScenePointsOptions` | `labels` | `std::vector<std::string>` | `empty` |
| `ScenePointsOptions` | `cmap` | `std::string` | `"viridis"` |
| `ScenePointsOptions` | `vmin` | `std::optional<double>` | `unset` |
| `ScenePointsOptions` | `vmax` | `std::optional<double>` | `unset` |
| `ScenePointsOptions` | `is_static` | `bool` | `false` |
| `ScenePointsOptions` | `rate_hz` | `std::optional<double>` | `unset` |
| `SceneLinesOptions` | `mode` | `std::string` | `"segments"` |
| `SceneLinesOptions` | `strip_lengths` | `std::optional<TensorView>` | `unset` |
| `SceneLinesOptions` | `indices` | `std::optional<TensorView>` | `unset` |
| `SceneLinesOptions` | `colors` | `std::optional<TensorView>` | `unset` |
| `SceneLinesOptions` | `values` | `std::optional<TensorView>` | `unset` |
| `SceneLinesOptions` | `color_per` | `std::string` | `empty` |
| `SceneLinesOptions` | `color` | `std::optional<std::array<uint8_t, 4>>` | `unset` |
| `SceneLinesOptions` | `width` | `std::optional<double>` | `unset` |
| `SceneLinesOptions` | `cmap` | `std::string` | `"viridis"` |
| `SceneLinesOptions` | `vmin` | `std::optional<double>` | `unset` |
| `SceneLinesOptions` | `vmax` | `std::optional<double>` | `unset` |
| `SceneLinesOptions` | `is_static` | `bool` | `false` |
| `SceneLinesOptions` | `rate_hz` | `std::optional<double>` | `unset` |
| `SceneArrowsOptions` | `colors` | `std::optional<TensorView>` | `unset` |
| `SceneArrowsOptions` | `values` | `std::optional<TensorView>` | `unset` |
| `SceneArrowsOptions` | `color` | `std::optional<std::array<uint8_t, 4>>` | `unset` |
| `SceneArrowsOptions` | `width` | `std::optional<double>` | `unset` |
| `SceneArrowsOptions` | `cmap` | `std::string` | `"viridis"` |
| `SceneArrowsOptions` | `vmin` | `std::optional<double>` | `unset` |
| `SceneArrowsOptions` | `vmax` | `std::optional<double>` | `unset` |
| `SceneArrowsOptions` | `is_static` | `bool` | `false` |
| `SceneArrowsOptions` | `rate_hz` | `std::optional<double>` | `unset` |
| `SceneMeshOptions` | `indices` | `std::optional<TensorView>` | `unset` |
| `SceneMeshOptions` | `normals` | `std::optional<TensorView>` | `unset` |
| `SceneMeshOptions` | `colors` | `std::optional<TensorView>` | `unset` |
| `SceneMeshOptions` | `values` | `std::optional<TensorView>` | `unset` |
| `SceneMeshOptions` | `uvs` | `std::optional<TensorView>` | `unset` |
| `SceneMeshOptions` | `texture` | `std::optional<TensorView>` | `unset` |
| `SceneMeshOptions` | `color` | `std::optional<std::array<uint8_t, 4>>` | `unset` |
| `SceneMeshOptions` | `cmap` | `std::string` | `"viridis"` |
| `SceneMeshOptions` | `vmin` | `std::optional<double>` | `unset` |
| `SceneMeshOptions` | `vmax` | `std::optional<double>` | `unset` |
| `SceneMeshOptions` | `is_static` | `bool` | `false` |
| `SceneMeshOptions` | `rate_hz` | `std::optional<double>` | `unset` |
| `SceneImageOptions` | `opacity` | `double` | `1.0` |
| `SceneImageOptions` | `is_static` | `bool` | `false` |
| `SceneImageOptions` | `rate_hz` | `std::optional<double>` | `unset` |
| `SceneDepthOptions` | `scale` | `std::optional<double>` | `unset` |
| `SceneDepthOptions` | `cloud` | `bool` | `false` |
| `SceneDepthOptions` | `cmap` | `std::string` | `"viridis"` |
| `SceneDepthOptions` | `vmin` | `std::optional<double>` | `unset` |
| `SceneDepthOptions` | `vmax` | `std::optional<double>` | `unset` |
| `SceneDepthOptions` | `is_static` | `bool` | `false` |
| `SceneDepthOptions` | `rate_hz` | `std::optional<double>` | `unset` |
| `SceneSegmentationOptions` | `opacity` | `double` | `0.6` |
| `SceneSegmentationOptions` | `is_static` | `bool` | `false` |
| `SceneSegmentationOptions` | `rate_hz` | `std::optional<double>` | `unset` |
<!-- END generated interfaces group SceneBoxesOptions SceneSegmentationOptions -->

Every optional tensor field above uses `std::optional<TensorView>`, optional colors use `std::optional<std::array<uint8_t, 4>>`, and optional scalars use `std::optional<double>`.

## Cameras, Transforms, Classes, and Clears

```cpp
bool Scene::camera(const std::string& path, const SceneCameraOptions& opts);
bool Scene::transform(const std::string& path, const std::array<float, 16>& col_major_4x4,
                      bool is_static = false);
bool Scene::classes(const std::vector<SceneClassEntry>& entries, bool is_static = false);
bool Scene::clear(const std::string& path = "", bool recursive = true, bool is_static = false);
```

- `camera()` places a pinhole camera at `path`. Child entities under `path` live in the 2-D pixel space of that camera.
- `transform()` sets the column-major 4x4 affine transform of the entity. Throws `std::invalid_argument` if `path` is empty.
- `classes()` publishes the sorted class table (`SceneClassEntry` holds `int32_t id = 0`, `std::string label`, and `std::optional<std::array<uint8_t, 4>> color`). Entries with no explicit color pick from a 16-entry palette by `id % 16`.
- `clear()` removes entities at `path` (and descendants when `recursive` is `true`). Static items stay unless `is_static` is `true`.

The session keeps the items that a slow viewer cannot take yet in a queue for each subscription. In this queue, a newer batch replaces the batch of the same entity and part, and a newer transform replaces the transform of the same entity. A clear drops the batches and transforms that it removes. The `max_rate` of the subscription holds for each part of an entity, and the newest batch waits until it can go. [Flow Control](../reference/wire-protocol-3-2.md#flow-control) gives the full rules.

The fields of `SceneCameraOptions` configure a pinhole camera.

<!-- BEGIN checked interfaces fields SceneCameraOptions -->
| Field | Type | Default | Purpose |
|---|---|---|---|
| `fx` | `double` | `0.0` | Horizontal focal length in pixels |
| `fy` | `double` | `0.0` | Vertical focal length in pixels |
| `cx` | `double` | `0.0` | Horizontal coordinate of the principal point in pixels |
| `cy` | `double` | `0.0` | Vertical coordinate of the principal point in pixels |
| `width` | `int` | `0` | Sensor width in pixels |
| `height` | `int` | `0` | Sensor height in pixels |
| `convention` | `std::string` | `"rdf"` | Camera coordinate convention |
| `plane_distance` | `std::optional<double>` | `unset` | Optional image plane distance in scene units |
| `is_static` | `bool` | `false` | Retain camera across non-static clears |
<!-- END checked interfaces fields SceneCameraOptions -->
