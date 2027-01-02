# Data Source Addition

Data enters Caliper through five paths: Python loaders, native C++ readers, catalog providers, live transports with telemetry feeds, and named GPU tensors. Choose the narrowest path that fits the lifetime and format of the data.

## Workspace Python Loaders

Create `loaders/<id>.loader.toml` in the workspace for a Python loader. Set `caliper_loader = 0`, and add a `[loader]` table with the same `id` as the file name. In `[input]`, set `reader = "python"` and set `path` to match one file. In `[reader]`, set `script` to the path of a Python file in the workspace. The path cannot contain `..`, and symbolic links must resolve inside the workspace.

Add at least one `[[output]]` entry with a `name`. Set either `tensor` or `table` in each entry. Give the name of one output of the script, or use `"*"` to select all outputs of that kind. See the checks in `src/core/loaders/loader.cpp`.

The user script defines `def load(path, out):` with no Caliper import. Inside `load()`, the script calls `out.tensor(name, array)`, `out.table(name, rows)`, `out.warn(text)`, or `out.torch_weights(file)`. `out.torch_weights()` calls `torch.load(file, map_location="cpu", weights_only=True)`, flattens nested dicts into tensor IDs, and converts `bf16` to `f32`. Each tensor receives the catalog `warnings` entry `"loaded weights-only from a pickle file"`.

The build embeds `sdk/python/caliper/loader_host.py`. On POSIX systems, `src/core/loaders/python_loader.cpp` starts the loader with `python -I` through `acp::run_process`. The child receives a restricted environment. The run stops after 120 seconds, unless `timeout_s` in `[reader]` sets a different limit of at most 3,600 seconds. Check the options for the child process in `src/core/loaders/python_loader.cpp`.

`read_python_manifest()` in `src/core/loaders/python_loader.cpp` checks `manifest.json` as untrusted input. It checks the size of each file and the total size. It rejects symbolic links and files with multiple links. `StoreWriter::run()` in `src/core/loaders/store.cpp` moves the files into `loader-outputs/<id>/run-<n>/`, runs `check_not_pickle()`, and ingests `.npy`, Parquet, or typed-CSV outputs. A fresh run requires `RunOptions::allow_python`. A rebuild checks the saved output again without a new script run.

## Native C++ Readers

Native C++ readers live in `src/core/loaders/` behind `ReaderKind` (`src/core/loaders/readers.h`). `ReaderKind` defines 12 values: `csv`, `parquet`, `json`, `jsonl`, `arrow`, `npy`, `npz`, `safetensors`, `hdf5`, `image`, `wav`, and `python`. Tabular readers (`src/core/loaders/tabular.cpp`) create DuckDB views or tables, while `arrow` returns `loader.arrow_not_available`. Tensor readers live in `src/core/loaders/safetensors.cpp`, `npy.cpp`, `npz.cpp`, `image.cpp`, `wav.cpp`, and `hdf5.cpp`, where `hdf5` returns `loader.hdf5_not_available` because builds never fetch `libhdf5`.

Reader inference in `src/core/loaders/inference.cpp` reads the start of a file and calls `sniff_format()` (`src/core/loaders/readers.cpp`). Before any native reader opens a file, `check_not_pickle()` (`src/core/loaders/pickle.cpp`) rejects unsafe pickle inputs with `loader.pickle_refused`. That check blocks `.pkl`, `.pickle`, `.pt`, `.pth`, `.ckpt`, and `.joblib` extensions plus protocol 2 to 5 headers (`\x80` followed by `2..5`). It also blocks zip `data.pkl` members, object-dtype `.npy` or `.npz` arrays, and protocol 0 to 1 heuristics on unknown extensions. When extension and magic bytes disagree, inference returns `loader.reader_mismatch`.

Follow these steps to add a native C++ `ReaderKind`:

1. Add the enum value in `src/core/loaders/readers.h`.
2. Register the name, extensions and options in `src/core/loaders/readers.cpp`. Update the reader classifications. If the file has magic bytes, map them to the format and the format to the reader.
3. Implement a table reader in `src/core/loaders/tabular.cpp`. Declare a tensor reader in `src/core/loaders/tensor_readers.h`. Add its source file to `src/core/loaders/CMakeLists.txt`.
4. Add tensor dispatch to `src/core/loaders/store.cpp` or table dispatch to `src/core/loaders/tabular.cpp`.
5. Add cases for magic bytes and pickle files to `src/core/loaders/tests/test_pickle.cpp`. Check format mismatches in `src/core/loaders/tests/test_loader.cpp` and a round trip in `src/core/loaders/tests/test_store.cpp`.

`StoreWriter::run()` in `src/core/loaders/store.cpp` writes derived tensors to temporary files under `tensors/`. It commits the database changes in one DuckDB transaction. After the commit, it renames each file to `tensors/<source-name>.npy`.

## Runtime Catalog Providers

Runtime catalog entries follow a closed 14-key JSON schema in `src/core/catalog/catalog_entry.cpp`. Each source ID uses `<kind>:<name>` up to 263 bytes. `CatalogKind` (`src/core/catalog/catalog_entry.h`) accepts `table`, `tensor`, `live`, `feed`, `metric`, and `run`, while `recording` stays reserved and refused. Every `origin` object uses a closed key set to keep strict tool schemas closed.

A provider implements `list()`, `describe()`, `sample()` and `revision()` from `CatalogProvider` in `src/core/catalog/catalog.h`. If the app serves the data to blueprints, also implement `CatalogDataSource` from `src/core/session/resolve.h`.

`Catalog` in `src/core/catalog/catalog.cpp` validates the entries. It resolves duplicate IDs by priority and then by registration order. See `src/core/catalog/catalog.h` for the statistics and slice limits of `sample_tensor()`.

Three host providers live in `src/runtime/catalog_providers/` and register through `register_catalog_providers()` in `src/runtime/catalog_providers/catalog_providers.cpp`:

<!-- by hand: The add_library() call in src/runtime/catalog_providers/CMakeLists.txt lists the implementations. The includes in catalog_providers.h name the headers. -->
| Provider File | Class | Default Limit | Source Backend and Concurrency Rule |
|---|---|---|---|
| `src/runtime/catalog_providers/live_catalog.cpp` | `LiveCatalog` | 64 MiB per view | Copies the newest live snapshots on the frame thread during `update()` |
| `src/runtime/catalog_providers/feed_catalog.cpp` | `FeedCatalog` | — | Reads `FeedStore` rings under short per-channel mutexes from any thread |
| `src/runtime/catalog_providers/metrics_catalog.cpp` | `MetricsCatalog` | 250 ms between updates | A background thread refreshes `MetricsStore` series summaries at most once per interval. |

For a new provider, add the source to `src/runtime/catalog_providers/CMakeLists.txt`. Update `src/runtime/catalog_providers/catalog_providers.h` and the code for registration and removal in `src/runtime/catalog_providers/catalog_providers.cpp`. Connect the provider in `src/app/builder/app_providers.cpp`. Add cases to `src/runtime/catalog_providers/tests/test_catalog_providers.cpp`.

For a new `CatalogKind`, update `src/core/catalog/catalog_entry.h`, `src/core/catalog/catalog_entry.cpp` and `src/core/blueprint/common.cpp`. Update the ID pattern, entry schema and list filter in `registry/commands.toml`. Refresh the [generated files](code-conventions.md#generated-files-and-manual-mirrors). Check resolution in `src/core/session/resolve.cpp` and add cases to `src/core/catalog/tests/test_catalog_entry.cpp`.

## Live Transport and Telemetry Feeds

For a live transport, implement `caliper_live::Source` from `src/compute/live/live_source.h`. Supply `label()`, `script()`, `start_unix_ms()`, `producer_pid()`, `producer_alive()`, `producer_dropped()` and `sync()`. Implement `take()`, `release_prev()`, `unclaim()`, `drew()` and `heartbeat()` for snapshots. A view has at most two claimed snapshots, the current one and the previous one. If no new snapshot exists, `take()` must return `false` promptly and keep both claims.

See `src/runtime/live/live_net_source.mm` for the optional event, data view and control methods. Connect the source in `src/runtime/live/live_core.cpp` and add it to the applicable source list in `CMakeLists.txt`.

To add a system sensor, select its provider in `src/core/platform/`. The providers are `src/core/platform/feed_provider_mac.mm`, `src/core/platform/feed_provider_linux.cpp` and `src/core/platform/feed_provider_win.cpp`. Use the common channel descriptions in `src/core/platform/system_feed.h` for the Mac and Linux providers.

Probe each sensor at startup. Register each available channel in `FeedStore`. The [feed service](../instruments/services/caliper-feed-v1.md) defines the sample rate and the channel history. Report the sample sequence number to the read callback. If a read fails, report zero without a sample. A test can wait for that result.

## Named Tensor Publication

Call `caliper.interp.publish(name, tensor)` to publish a tensor as `live:<name>`. The function in `sdk/python/caliper/interp/__init__.py` uses `sdk/python/caliper/_publish.py`. This module detaches the tensor and updates `_TENSORS` under `_programs._LOCK`.

Names must match `[A-Za-z0-9_][A-Za-z0-9_.-]*` and cannot collide with parameters, buffers, `.grad` tensors, or `.act` outputs of the watched model. The resolver in `sdk/python/caliper/_programs.py` can wait for the first publication of each exact name in `INTERPRETATION_TENSORS`. If a watch lease applies, the publisher checks it before the update. A change of model can cause `interpret.watch_changed`.
