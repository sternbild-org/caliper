# Caliper Py Reference

Caliper Py gives a PyTorch script live views of its tensors, run control, and model interpretability. The package version is `0.1.0`, and `caliper.__version__` is `"0.1.0"`. The Apple Silicon wheel uses the `macosx_14_0_arm64` tag. The Linux aarch64 source build supplies a wheel for CUDA training with local POSIX sessions, GPU programs, and network streams. Both wheels require Python 3.12 or later. See [Installation](../introduction/installation.md) and [Linux Training Build](../development/setup-and-build.md#linux-training-build).

The calls of Caliper Py and `caliper.live` live on these pages:

- [View Calls](view-calls.md): `show`, `points`, `series`, `histogram`, and `watch`, with the rate limit.
- [Routes and Inspection](routes-and-inspection.md): routing, `session`, `window`, `offscreen`, `run`, `spin`, `flush`, `close`, `remove`, the inspection helpers, and `caliper.live`.
- [Network Streaming Calls](network-streaming-calls.md): `serve`, `connect`, and `widget`.
- [Scene Calls](scene-calls.md): `scene` and its calls for points, lines, arrows, boxes, meshes, images, depth, segmentation, cameras, entity transforms, the class table, and clears.
- [Data View Calls](data-view-calls.md): `dims`, `data_view`, `set_data_view`, `offer`, and `update`.
- [Run Control Calls](run-control-calls.md): `step`, `finish`, `pause`, `param`, `action`, `items`, and `controls`.
- [Interpretability Calls](interpretability-calls.md): `publish`, `load_backend`, `Tracer`, `Graph`, `FeatureIndex`, `LiveFeatureIndex`, `patch_sweep`, and test backend builders in `caliper.interp`.

[Live Sessions](live-streaming.md) explains the design, and [MNIST](../examples/mnist.md) walks through a complete training script.

Importing the package does not touch GLFW, AppKit, Metal or torch. The native extension loads on first use. Tensor views can convert array inputs with `torch.as_tensor`. Scene calls use `torch.from_numpy` for NumPy arrays. A series also accepts Python numbers directly. Scene calls detach tensors that require gradients.

## Constants and Types

::: caliper.CMAPS

::: caliper.SERIES_CAPACITY

::: caliper.DEFAULT_RATE_HZ

::: caliper.ShowStats
    options:
      members: false

The native module attributes `HAVE_VIEWS`, `HAVE_LIVE_VIEWS`, `VIEW_FLAG_RAW`, `VIEW_FLAG_WAIT_GPU`, `EMBED_API_VERSION` and `HEATMAP_IMAGE_VIA_LIVE_APPLY` have no Python source. Reading one loads the extension.

View names in a session are 1 to 63 bytes, and a session holds at most 64 views. Reusing a name with another kind rebuilds the view. A change of shape, dtype or device reallocates its slots.

## Environment Variables

<!-- BEGIN generated registry env CALIPER_SESSION CALIPER_DATA_DIR CALIPER_VIEWER CALIPER_PY_LOG CALIPER_PY_LIVE_APPLY -->
| Variable | Effect |
|---|---|
| `CALIPER_DATA_DIR` | Moves the entire [App-Data Folder](../reference/folders-and-environment.md#app-data-folder) for Caliper App, Caliper CLI, Caliper C++, Caliper Viewer, and Caliper Py. |
| `CALIPER_SESSION` | Set to `0` to prevent the first view call from automatic live-session creation. |
| `CALIPER_VIEWER` | Sets the `caliper-viewer` executable path in place of the binary inside Caliper Py. |
| `CALIPER_PY_LOG` | Set to any non-zero value to echo diagnostic lines from the in-process core of the Caliper C++ view part to stderr. |
| `CALIPER_PY_LIVE_APPLY` | Set to `0` to route heatmap and image snapshots through the direct tensor path of the Caliper C++ view part instead of `live_apply`. |
<!-- END generated registry env CALIPER_SESSION CALIPER_DATA_DIR CALIPER_VIEWER CALIPER_PY_LOG CALIPER_PY_LIVE_APPLY -->

## Threading

Any thread may call the view calls (`show`, `points`, `series`, `histogram` and the hooks of `watch`), `flush`, `remove` and `stats`. A module lock serializes them. `window()` and `offscreen()` must be called from the main thread. `run()`, `frame()` and `spin()` must also be called from the main thread while a real window is open. They raise `RuntimeError` otherwise.
