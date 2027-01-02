---
kind: reference
figure: none
---

# Scene Calls

The scene calls of Caliper Py log 3-D and 2-D geometry for network viewers that support scene display.

## Scene Model

A scene is a live view of 3-D or 2-D geometry: a tree of entities, named by
entity paths such as `"world/cloud"`, each holding batches of points, lines,
arrows, boxes, a mesh or an image, or a pinhole camera, and each placed by an
entity transform. Scenes travel on the network route only, over
`caliper.serve()` or a hub, through
[Caliper Net 3.2](../reference/wire-protocol-3-2.md). With only the live session or
the in-process window open, the first scene call warns once and scene calls
do nothing there. Caliper App, Caliper Viewer (`caliper-viewer`),
notebook widgets, and Caliper JS draw a scene on the GPU
([Caliper Viewer](viewer.md#scene-windows)). In a browser it needs WebGPU and Caliper's WebAssembly views, and
without them the scene's plate shows a notice in its place. The scene view
draws points, lines (segments, strips, and index-pair edges), and meshes. The renderer also supports arrows, boxes, color images, depth images, and masks within the limits of each piece
([Versioning](../reference/wire-protocol-3-2.md#versioning)).

<!-- fragment: Supply a notebook with point and edge data, a camera rotation and an image. -->
```python
scene = caliper.scene("world", up="+z", view_camera={"target": (0, 0, 0.5), "azimuth": 30.0})
scene.classes({0: "floor", 1: "obstacle"})
scene.points("room/cloud", xyz, class_ids=(xyz[:, 2] > 0.05).int(), static=True)
scene.transform("rig/left", translation=(-0.06, -2.5, 1.2), rotation=forward_y, static=True)
scene.camera("rig/left", width=640, height=480, focal=525.0, static=True)
scene.image("rig/left/rgb", frame)                      # in the camera's pixel space
scene.lines("graph/edges", pos, indices=edge_index.T, values=weight, cmap="magma")
caliper.widget("world", "scene", height=480)
```

[](){#caliper.scene}
## `scene`

::: caliper.scene
    options:
      show_root_heading: false
      show_root_toc_entry: false

When no route is open, the first call can try to open a live session. The view shows `units`
on its scale bar, with an SI prefix for m, s and g, and `units=""` shows the number alone. The starting camera
travels in the scene's entry in VIEWS, and a view moves to a new one only until a person moves its camera.
`caliper.widget(name, "scene")` shows the scene in a notebook.

`caliper.close()` keeps the scene and its retained data for the next session.
`caliper.remove(name)` removes the scene and its data. At script exit, Caliper Py waits for the device
to finish each upload from a private host copy. Then it releases the copies and the retained scenes
before Python clears PyTorch.

## Primitives

Each call logs one part of the entity at `path` and replaces the batch that
part held. The empty path is the scene's root, which may hold batches too. A call returns `True` when it takes a snapshot, even for a static batch without a viewer. An unwatched or rate-limited dynamic batch returns `False`.

The arguments of each call are in the [`Scene`][caliper.Scene] reference below.

The rows of `colors` and `values` are N for points and arrows, V, S or E for
lines, and V for a mesh. `colors` and `values` together raise `ValueError`,
and so do a shape, dtype or row count that does not fit, a bad path, an odd
number of segment vertices, strip lengths that do not add up (when they are
host data), `indices` with `strip_lengths`, `uvs` without `texture`, rotations
of 2-D boxes, a mesh without indices whose vertex count is not a multiple of 3,
a batch over the limits (4,194,304 points, vertices, edges or triangles,
1,048,576 arrows, boxes or strips, images of 8,192 pixels on a side, 1,024
entities and 2,048 batches in a scene), and a part the entity cannot hold: a
primitive at an entity that holds a camera, 3-D data under a camera, whose
children live in its 2-D pixel space, and in a 3-D scene an image that is not
under a camera logged before it. The checks run on each call. They read no value of a device tensor. An argument of the wrong type raises
`TypeError`. For delivery, Caliper converts strip lengths to 32-bit integers. The network thread checks the converted lengths in CPU memory. If their sum differs from V or any length is below 1, it warns and drops the batch. The call can return `True` before this check. `items=`, `blend=` and the instance arrays of
a mesh are not supported and raise `NotImplementedError`, for example
`items= is not supported (picking and linked selection)`.

### Call Cost

Without a viewer, a dynamic call skips the snapshot and copies no device tensor. With a viewer attached and the batch due, the snapshot is built once
on the device of its arrays: the casts, colors as RGBA, 2-D box corners turned
into centers, the per-axis bounds, and the value range (sent as `stats`, where a
depth image's range leaves out zeros and non-finite depths), and the budget
of the default data view, which samples more than 100,000 points or segments
by stride. CPU arrays use ordinary host memory. Each resource above 8 MiB travels in RESOURCE parts, up to 128 MiB per buffer resource and 256 MiB per texture resource. A batch above 512 MiB or a single resource above its limit raises `ValueError`.

A scene call does not wait for the operations of an MPS or CUDA device. The producer queues the copies of device arrays into pinned host memory and records one event for each device. The network thread reads the copies after these events. A call can mix device arrays with CPU arrays. The call can wait only in these cases:

- The CUDA driver loads a kernel at its first launch in a process, and this load can wait for the device.
- A list or tuple holds device tensors in place of numbers. Python reads each number, and each read waits. Pass one tensor to avoid this.
- Caliper Py has no adapter for the device of a tensor. The call then copies the tensor to the CPU and waits for that copy.

On CUDA, the copies run on the current stream of the calling thread. If a script writes a tensor on another stream, it must order the two streams, as for each PyTorch operation.

### Piece Form

Caliper App, Caliper Viewer, and WebAssembly views announce `scene_pieces`. Every drawable part uses its library piece. The network thread packs host arrays into RESOURCE messages, then sends the update that names them. It packs each batch once and shares the bytes across subscriptions. A newer batch can replace an unsent batch before this work starts.

Points, lines, arrows, boxes, meshes, color images, depth images, and segmentation images use this form. Mesh textures travel as texture resources. The network thread decodes bounded PNG and JPEG images with Pillow, then sends RGBA texture resources. The training thread does not decode images or pack resources.

A viewer without `scene_pieces` receives cameras, transforms, class tables, and clears. It receives no drawable batches. Saved per-shape updates remain readable through the recording converter. See [Piece Form](../reference/wire-protocol-3-2.md#piece-form) for resource layouts and source metadata.

### Static Items

A batch logged with `static=True` is copied once at the call,
even with nothing attached, and the producer retains it, a newer static batch
of the same entity part replacing it. The rate limit never drops one. A
batch logged without `static` is snapshotted only while a viewer watches the
scene. The producer retains the newest completed batch of each part for the view.

### Rate Limits

Each batch, an entity path and part, has its own rate limit
(`rate`, else the scene's, else 60 per second), and a viewer's `max_rate`
applies to each entity part of its subscription, the newest batch replacing
one still waiting. The step that ends in a hold of the run takes one batch of
each part at any rate.

## Cameras, Entity Transforms, Class Table and Clears

The arguments of `camera`, `transform`, `classes` and `clear` are in the [`Scene`][caliper.Scene] reference below.

A camera sits at an entity of its own, posed by that entity's transform. The
entity holds no primitive, the root holds no camera, and a camera is never
under another. Its children live in its pixel space, where images, 2-D points,
lines, arrows, and boxes sit. If a value of a transform is an MPS or CUDA tensor, the producer composes the matrix on that device and copies it without a wait. A numeric transform
runs on the CPU. A clear removes the entity's primitives, camera, and
transform, and its subtree's with `recursive`. Static parts stay unless the
clear is static too, and `clear("", recursive=True)` empties the scene's live
data. These four calls are small: the producer keeps them whether or not a
viewer is attached, the rate limit never drops them, a clear applies at once
to what it keeps, and each returns `True`. A viewer's pending entity
transforms merge into one message, the newest of each entity.

## Late Viewers

A new subscriber receives a reset, the class table if present, then ready static and dynamic transforms. Cameras follow in path and part order. Subscribers that negotiate `scene_pieces` also receive retained drawable batches in that order. Pending copies can arrive later. For a batch that the scene did not keep, the viewer must wait for a new call.

[](){#caliper.Scene}
## `Scene`

::: caliper.Scene
    options:
      show_root_heading: false
      show_root_toc_entry: false
