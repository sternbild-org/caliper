# Data Source Addition

Data enters Caliper through five paths: Python loaders, native C++ readers, catalog providers, live transports with telemetry feeds, and named GPU tensors. Choose the narrowest path that fits the lifetime and format of the data.

## Workspace Python Loaders

Use a Python loader for a custom format that needs no native reader. Create `loaders/<id>.loader.toml` in the workspace. In `[input]`, set `reader = "python"` and set `path` to match one file. In `[reader]`, set `script` to a workspace file with no `..` segments. Add a `[[output]]` entry for each tensor or table selection. The parser in `src/core/loaders/loader.cpp` checks the recipe.

Define `load(path, out)` in the file that `reader.script` names. The Python loader in `sdk/python/caliper/loader_host.py` supplies `out`. The script needs no Caliper import. Inside `load()`, the script calls `out.tensor(name, array)`, `out.table(name, rows)`, `out.warn(text)`, or `out.torch_weights(file)`. `out.torch_weights()` calls `torch.load(file, map_location="cpu", weights_only=True)`, flattens nested dicts into tensor IDs, and converts `bf16` to `f32`. Each tensor receives the catalog `warnings` entry `"loaded weights-only from a pickle file"`.

The build embeds `sdk/python/caliper/loader_host.py`. On POSIX systems, `src/core/loaders/python_loader.cpp` calls `acp::run_process` to start the Python loader with `python -I`. The child receives a restricted environment. The runner in `src/core/platform/subprocess_posix.cpp` applies the loader time limit and retains a limited amount of output per stream.

`read_python_manifest()` in `src/core/loaders/python_loader.cpp` checks `manifest.json` and rejects output files with symbolic links or multiple hard links. `StoreWriter::run()` in `src/core/loaders/store.cpp` requires `RunOptions::allow_python` to execute a script. The command layer sets this flag after user approval, as `src/core/loaders/python_loader.h` describes. The store can reuse checked outputs without script execution. It moves new outputs to `loader-outputs/<id>/run-<n>/` and checks selected files with `check_not_pickle()` before import.

## Native C++ Readers

Native C++ readers live in `src/core/loaders/` behind `ReaderKind` (`src/core/loaders/readers.h`). `ReaderKind` defines 12 values: `csv`, `parquet`, `json`, `jsonl`, `arrow`, `npy`, `npz`, `safetensors`, `hdf5`, `image`, `wav`, and `python`. Tabular readers (`src/core/loaders/tabular.cpp`) create DuckDB views or tables, while `arrow` returns `loader.arrow_not_available`. Tensor readers live in `src/core/loaders/safetensors.cpp`, `src/core/loaders/npy.cpp`, `src/core/loaders/npz.cpp`, `src/core/loaders/image.cpp`, `src/core/loaders/wav.cpp`, and `src/core/loaders/hdf5.cpp`, where `hdf5` returns `loader.hdf5_not_available` because builds never fetch `libhdf5`.

Reader inference in `src/core/loaders/inference.cpp` reads up to 16 bytes of a file and calls `sniff_format()` (`src/core/loaders/readers.cpp`). Before any native reader opens a file, `check_not_pickle()` (`src/core/loaders/pickle.cpp`) rejects unsafe pickle inputs with `loader.pickle_refused`. That check blocks `.pkl`, `.pickle`, `.pt`, `.pth`, `.ckpt`, and `.joblib` extensions plus protocol 2 to 5 headers (`\x80` followed by `2..5`). It also blocks zip `data.pkl` members, object-dtype `.npy` or `.npz` arrays, and protocol 0 to 1 heuristics on unknown extensions. When extension and magic bytes disagree, inference returns `loader.reader_mismatch`.

Follow these steps to add a native C++ `ReaderKind`:

1. Add the enum value in `src/core/loaders/readers.h`.
2. Register the name, extensions and options in `src/core/loaders/readers.cpp`. Update the tabular and single-tensor classifications. If the format has magic bytes, map them to the format and the format to the reader.
3. Implement a tabular reader in `src/core/loaders/tabular.cpp`. For a tensor reader, add the declaration to `src/core/loaders/tensor_readers.h`. Follow `src/core/loaders/npy.cpp` for the implementation and register the new file in `src/core/loaders/CMakeLists.txt`.
4. Add tensor dispatch to `src/core/loaders/store.cpp`. For a tabular reader, use the dispatch in `src/core/loaders/tabular.cpp`.
5. Add magic-byte and pickle cases to `src/core/loaders/tests/test_pickle.cpp`. Check format mismatches in `src/core/loaders/tests/test_loader.cpp` and a round trip in `src/core/loaders/tests/test_store.cpp`.

`StoreWriter::run()` in `src/core/loaders/store.cpp` commits the database changes in one DuckDB transaction. It writes derived tensors to temporary files under `tensors/`. After the commit, it renames those files to `tensors/<source-name>.npy`.

## Runtime Catalog Providers

Runtime catalog entries follow a closed 14-key JSON schema in `src/core/catalog/catalog_entry.cpp`. Each source ID uses `<kind>:<name>` up to 263 bytes. `CatalogKind` (`src/core/catalog/catalog_entry.h`) accepts `table`, `tensor`, `live`, `feed`, `metric`, and `run`, while `recording` stays reserved and refused. Every `origin` object uses a closed key set to keep strict tool schemas closed.

A provider implements `list()`, `describe()`, `sample()` and `revision()` from `CatalogProvider` in `src/core/catalog/catalog.h`. If blueprints read the data, also implement `CatalogDataSource` from `src/core/session/resolve.h`. The catalog in `src/core/catalog/catalog.cpp` validates each entry and resolves duplicate IDs by priority and then by registration order. The sample checks in `src/core/catalog/tensor_sample.cpp` select a stride for large tensors.

Three host providers live in `src/runtime/catalog_providers/` and register through `register_catalog_providers()` in `src/runtime/catalog_providers/catalog_providers.cpp`:

| Provider File | Class | Source Backend and Concurrency Rule |
|---|---|---|
| `src/runtime/catalog_providers/live_catalog.cpp` | `LiveCatalog` | Copies newest live snapshots up to 64 MiB on the frame thread during `update()` |
| `src/runtime/catalog_providers/feed_catalog.cpp` | `FeedCatalog` | Reads `FeedStore` rings under short per-channel mutexes from any thread |
| `src/runtime/catalog_providers/metrics_catalog.cpp` | `MetricsCatalog` | Refreshes `MetricsStore` series summaries on a background thread at most every 250 ms |

For a new provider, follow the example in `src/runtime/catalog_providers/feed_catalog.cpp`. Add the source to `src/runtime/catalog_providers/CMakeLists.txt`. Update the provider references in `src/runtime/catalog_providers/catalog_providers.h`. Register and remove each applicable interface in `src/runtime/catalog_providers/catalog_providers.cpp`. Add any host updates to `src/app/builder/app_providers.cpp` and cases to `src/runtime/catalog_providers/tests/test_catalog_providers.cpp`.

For a new kind, update `src/core/catalog/catalog_entry.h`, `src/core/catalog/catalog_entry.cpp` and `src/core/blueprint/common.cpp`. Add the kind to the ID pattern, entry schema and list filter in `registry/commands.toml`. Run `python3 tools/registry/registry.py --write` to update the [generated files](code-conventions.md#generated-files-and-manual-mirrors). For a served kind, update `src/core/session/resolve.cpp`, storage in `src/core/session/resolve.h` and access in `src/core/session/resolve_served.cpp`. Check the kind in `src/core/catalog/tests/test_catalog_entry.cpp`.

## Live Transport and Telemetry Feeds

For a live transport, implement `caliper_live::Source` from `src/compute/live/live_source.h`. Supply `label()`, `script()`, `start_unix_ms()`, `producer_pid()`, `producer_alive()`, `producer_dropped()` and `sync()`. Keep the current and previous snapshot claims through `take()`, `release_prev()`, `unclaim()`, `drew()` and `heartbeat()`. If no new snapshot exists, return promptly from `take()` without a change to either claim.

Follow `src/runtime/live/live_net_source.mm` for the optional event, data view and control methods. Connect the source in `src/runtime/live/live_core.cpp` and register the implementation in the applicable build target in `CMakeLists.txt`.

For a telemetry channel, update the applicable provider in `src/core/platform/feed_provider_mac.mm` or `src/core/platform/feed_provider_win.cpp`. Probe the sensor at startup. If the sensor is available, call `FeedStore::add_channel()` and add the sampler. Report each result through `publish()` or `read_failed()`. The test in `src/core/platform/tests/test_feed_provider.cpp` waits for the `on_read` callback of `feed_provider_start()`.

## Named Tensor Publication

Call `caliper.interp.publish(name, tensor)` and bind `live:<name>` as a program input. The public function in `sdk/python/caliper/interp/__init__.py` uses `sdk/python/caliper/_publish.py`. This module detaches the tensor and updates `_TENSORS` under the lock from `sdk/python/caliper/_programs.py`.

Names must match `[A-Za-z0-9_][A-Za-z0-9_.-]*` and cannot collide with parameters, buffers, `.grad` tensors, or `.act` outputs of the watched model. `INTERPRETATION_TENSORS` lists the exact names that can await an initial value. For a group of related tensors, follow `sdk/python/caliper/interp/_graph.py`. Its `_publication_scope()` checks the watch lease and raises `interpret.watch_changed` if the model changed.
