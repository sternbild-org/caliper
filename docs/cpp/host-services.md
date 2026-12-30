---
kind: procedure
---

# Host Services

An embedding program accesses the same host-neutral services that instruments receive through `caliper_core_get_service(core, id)`. No ImGui, Metal, Vulkan, LibTorch, or DuckDB headers cross this boundary. Services exchange data through C structs, `CaliperTensor`, and Arrow C streams (`ArrowArrayStream`).

## Service Lookup and Lifetime

`caliper_core_get_service(core, id)` returns a process-static C function table for any known service ID. It returns `NULL` for an unknown ID or a `NULL` core. The table stays valid from `caliper_core_create()` until `caliper_core_shutdown()`.

The `caliper-embed` package installs all service headers under `include/caliper-embed/caliper/services/`, beside `caliper/tensor.h` and `caliper/arrow_c.h`. Include the header for each service you use and cast the returned pointer to its struct type.

<!-- BEGIN checked interfaces services -->
| Service ID | Header | Struct | Thread Rule | Purpose |
|---|---|---|---|---|
| `caliper.artifacts.v1` | `services/artifacts_v1.h` | `CaliperArtifactsV1` | Any thread | Store content-addressed blobs by SHA-256 and resolve paths (`path_of` uses a thread-local buffer). |
| `caliper.data.v1` | `services/data_v1.h` | `CaliperDataV1` | Any thread | Run SQL over `data.duckdb`, register CSV or Parquet datasets, and stream Arrow results. |
| `caliper.device.v1` | `services/device_v1.h` | `CaliperDeviceV1` | Any thread | Query the negotiated compute device kind, ordinal, name, and free-memory hint. |
| `caliper.feed.v1` | `services/feed_v1.h` | `CaliperFeedV1` | Any thread | Read platform hardware telemetry channels sampled at 10 Hz on macOS and Windows. |
| `caliper.jobs.v1` | `services/jobs_v1.h` | `CaliperJobsV1` | Any thread | Submit background worker jobs with progress reporting and cooperative cancel. |
| `caliper.log.v1` | `services/log_v1.h` | `CaliperLogV1` | Any thread | Emit reentrant log lines (routed to `CaliperCoreDesc.log_fn` with `[instrument] ` prefix). |
| `caliper.metrics.v1` | `services/metrics_v1.h` | `CaliperMetricsV1` | Any thread | Write runs, scalars, histograms, images, and hyperparameters to `metrics.duckdb`. |
| `caliper.metrics.v1_1` | `services/metrics_v1_1.h` | `CaliperMetricsV1_1` | Non-frame threads | Adds `query()` for read-only SQL with an `ArrowArrayStream` result and `last_error()` for the cause of a refusal. |
| `caliper.tensor_bridge.v1` | `services/tensor_bridge_v1.h` | `CaliperTensorBridgeV1` | Frame thread only | Upload tensors to GPU textures. |
| `caliper.tensor_bridge.v1_1` | `services/tensor_bridge_v1_1.h` | `CaliperTensorBridgeV1_1` | Frame thread only | Adds `caps()` and stream-ordered handoff. |
| `caliper.tensor_bridge.v1_2` | `services/tensor_bridge_v1_2.h` | `CaliperTensorBridgeV1_2` | Frame thread only | Adds imports of `MTLBuffer` and CUDA device allocations. |
| `caliper.ui.v1` | `services/ui_v1.h` | `CaliperUiV1` | Frame thread only | Expose the ImGui, ImPlot, and ImPlot3D contexts and the allocator pair of the active core. |
| `caliper.ui.v1_1` | `services/ui_v1_1.h` | `CaliperUiV1_1` | Frame thread only | Adds `dock_hint` for window roles in a docked layout. In an embedded core, the call does nothing because the core installs no dock-hint sink. |
<!-- END checked interfaces services -->

Do not call SQL or DuckDB store methods on the frame thread, because store I/O can stall UI frames. Call `metrics`, `data`, and `artifacts` services from worker or background UI threads. See the [Service Catalog](../instruments/services/service-catalog.md) for every function signature.

## Background Jobs and Live Metrics

The project in `examples/host_metrics/` links to `caliper::embed`. It checks that the query returns one scalar for each step.

The worker writes one batch, ends the run and reads the samples through an Arrow C stream. The caller waits for the worker with `caliper_core_shutdown()` before it reads the result. This call requests cancellation and joins the workers before it closes the stores. The example completes its short batch as one unit. For longer jobs, check for cancellation between batches.

```c
--8<-- "examples/host_metrics/main.c:example"
```

`caliper.metrics.v1_1` enforces read-only SQL and rejects statements other than one `SELECT` (or read-only DuckDB introspection `PRAGMA`). On refusal, `query()` returns `false`, leaves `*out` untouched, and records the reason in `reader->last_error()`.

Always release both the `ArrowSchema` and every non-empty `ArrowArray`, then call `stream.release(&stream)` once.

## Artifacts, Data, Device, and Logs

Every other any-thread service follows the same lookup pattern:

- **Content-addressed artifacts (`caliper.artifacts.v1`).** Call `put(name, bytes, len, run, out_digest)` to store bytes at `<data_dir>/artifacts/<digest>` by their SHA-256 digest (64 hex characters). The store records the metadata index in `<data_dir>/artifacts.duckdb`. Duplicate bytes share one file. Call `path_of(digest_or_name)` to locate the file on disk. Copy the returned path before your next `artifacts` call on that thread.
- **Analytical SQL store (`caliper.data.v1`).** Call `register_dataset(name, uri)` to bind a dataset to a SQL identifier. The `uri` argument accepts a `.parquet` or `.csv` file path, or the identifier of a SQL table or view in the store. Call `query(sql, &stream)` or `open_dataset(name, &stream)` to drain Arrow batches.
- **Compute device (`caliper.device.v1`).** Call `kind()`, `index()`, `name()`, and `free_memory_hint()` to inspect the Metal, CUDA, or CPU device. You need no ML library link.
- **Structured log service (`caliper.log.v1`).** When `CaliperCoreDesc.log_fn` is set, calls to `log->log(level, msg)` reach `log_fn` tagged with `[instrument] ` instead of `stderr`.

When `CaliperCoreDesc.data_dir` is set, `metrics.duckdb`, `data.duckdb`, and artifacts all reside under that directory for the lifetime of the core. `caliper_core_shutdown()` joins all active jobs first, then closes every DuckDB store cleanly before it returns.
