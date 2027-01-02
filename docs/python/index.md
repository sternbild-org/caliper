# Caliper Py

Caliper Py adds live tensor views, run control, and model interpretability to PyTorch scripts and notebooks. A script can call `caliper` functions inside its training loop while viewers attach and detach. Package setup is in [Installation](../introduction/installation.md), and a complete end-to-end training script is in [MNIST](../examples/mnist.md).

## Package Architecture

A view call can take a snapshot for each eligible route. The network route reduces a tensor on its device, copies the result to host memory, and can group series values before the copy. A local live session writes into POSIX shared memory on macOS and Linux, while an in-process window renders on a background thread on macOS. A network stream sends snapshots over a loopback WebSocket to Caliper JS, a notebook widget, Caliper App, or a `caliper serve` hub.

```mermaid
flowchart LR
    script["Training Script"] -->|shared memory| viewer["Caliper App or Caliper Viewer"]
    script -->|WebSocket| browser["Caliper JS or Widget"]
    script -->|WebSocket| hub["Hub"]
    hub -->|WebSocket| browser
    browser -->|controls| script
```

A view call can open a session or retain network series values before a viewer attaches. A synchronous offscreen call flushes the view update and requests a frame when one is due. Four optional C++ and nanobind extensions accelerate in-process rendering, shared-memory transport, GIL-free network I/O, and GPU programs.

## Concepts

The concept pages explain how Caliper Py moves tensors, avoids waits, and hosts controls and interpretability:

- [Live Sessions](live-streaming.md): Session lifecycle, viewer attachment, display modes, slot rings, and rate limits.
- [Data Views](data-views.md): View kinds and device-side slicing, reduction, tiling, and budgets.
- [Zero-Copy Tensors](zero-copy-tensors.md): Metal and Vulkan tensor handoff, sync rungs, and imported allocations.
- [Native Modules](native-modules.md): The four C++ extensions (`_native`, `_live`, `_netio`, and `_producer`).
- [Network Streaming](network-streaming.md): Loopback WebSocket transport, latest-wins delivery, and hub routing.
- [Run Control](run-control.md): Checkpoints, live parameters, actions, interventions, and control permissions.
- [Interpretability Layer](interpretability-layer.md): Backends, sparse dictionaries, feature indexes, attribution graphs, steering, and hosted inference.

## Guides

Each guide shows one focused task with short code snippets:

- [Tensor Views](tensor-views.md): Publish heatmaps, series, 3-D point clouds, and histograms from a training step.
- [Model Watching](model-watching.md): Attach `caliper.watch()` to a PyTorch model and optimizer.
- [Caliper Viewer Attachment](script-attachment.md): Connect Caliper App, Caliper Viewer (`caliper-viewer`), an in-process window, or notebook widgets.
- [Network Streams](stream-links.md): Stream from one script with `caliper.serve()` or route multiple runs through `caliper serve`.
- [Script Control](script-control.md): Add checkpoints, live parameters, actions, pauses, and linked selections.
- [Model Interpretability](interpretability.md): Load a transformer backend, inspect features, trace circuits, steer logits, and run patch sweeps.

## Reference

The reference pages list every public symbol, option, and environment variable in Caliper Py:

- [Caliper Py Reference](caliper-lib-api.md): Package constants, types, environment variables, and threading rules.
- [View Calls](view-calls.md): `show`, `points`, `series`, `histogram`, `audio`, `watch`, and rate limits.
- [Routes and Inspection](routes-and-inspection.md): Route lifecycle, inspection helpers, and `caliper.live`.
- [Network Streaming Calls](network-streaming-calls.md): `serve`, `connect`, and `widget`.
- [Data View Calls](data-view-calls.md): `dims`, `data_view`, `set_data_view`, `offer`, and `update`.
- [Run Control Calls](run-control-calls.md): `step`, `finish`, `pause`, `param`, `action`, `items`, `controls`, and managed runs.
- [Scene Calls](scene-calls.md): 3-D and 2-D geometry batches, cameras, transforms, and clears.
- [Interpretability Calls](interpretability-calls.md): `publish`, `load_backend`, `Tracer`, `Graph`, `FeatureIndex`, `LiveFeatureIndex`, `patch_sweep`, and test backends.
- [Caliper Viewer](viewer.md): Command-line options, display layouts, pickers, and run bar behavior.
