# caliper.artifacts.v1

Service id `caliper.artifacts.v1` is a content-addressed artifact store. It keeps deduplicated, lineage-tracked checkpoints and exports.

## Calls

<!-- c-api calls sdk/instrument/include/caliper/services/artifacts_v1.h -->

## Ids

<!-- c-api ids sdk/instrument/include/caliper/services/artifacts_v1.h -->

## Semantics

The store keeps checkpoints and exports under a key that comes from their content. It deduplicates them on disk and links each one to the run that produced it. An instrument calls all three entry points from a **job thread**. Hashing uses **sha256**, and a `put` writes the digest into `out_digest[65]` as **64 hex chars + NUL**.

The digest is a pure function of the bytes, so identical bytes always land at the same path.

**Deduplication.** If an instrument stores the same bytes twice, the second `put` finds the file on disk and **skips the write**. The store keeps one file, not two. The index still records the newer `(name, run, ts)` against the same digest.

**Name Resolution.** If an instrument reuses a name for new bytes, the store adds a new row with a new `ts`. `path_of` and `exists` first look for an exact digest match. The digest identifies the same blob even if another blob has that digest as its name. If no digest matches, the store selects the newest row with that name.

**Run Lineage.** The `run` argument links a blob to the `caliper.metrics.v1` run that produced it. The value `run = 0` means the blob is unlinked, for example a standalone export. Caliper App can list the artifacts of a run with its `by_run` query, so a checkpoint always knows which run made it.

**File Errors.** Caliper App supplies the service even if the store fails to open. If the store cannot open, check or write a file, `put` returns `false`, `path_of` returns `nullptr`, and `exists` returns `false`. No exception crosses the C boundary. For an unknown digest or name, `path_of` returns `nullptr` and `exists` returns `false`.

### Threading and String Lifetime

Caliper App serializes every method internally, in the same way as [MetricsStore](caliper-metrics-v1.md#thread-callability). Job threads can thus call `put` concurrently. The app destroys the store after it joins its job threads. As a result, a `put` right before a cancel cannot fault. Caliper App waits for each callback to return (see [`caliper.jobs.v1`](caliper-jobs-v1.md)).

The artifacts index opens with its own DuckDB thread count and memory limit. Set them with `CALIPER_DUCKDB_ARTIFACTS_THREADS` and `CALIPER_DUCKDB_ARTIFACTS_MEMORY_LIMIT`. `CALIPER_DUCKDB_THREADS` sets the thread count for only the three service stores (`data.duckdb`, `metrics.duckdb`, and `artifacts.duckdb`). `CALIPER_DUCKDB_MEMORY_LIMIT` sets the memory limit for those three stores, and for `workspace.duckdb` when the caller supplies no memory limit. The defaults and the precedence are in [`caliper.data.v1`: Resource limits](caliper-data-v1.md#resource-limits).

!!! warning "`path_of` returns a host-owned string, valid only until your next call"
    The `const char*` from `path_of` points at host-owned storage. It stays valid until the next `artifacts.v1` call. Copy it into a `std::string` at once if you call the service again before you use it.
    The app keeps this storage per thread. Thus two threads that call `path_of` get independent buffers. A second call on the same thread still overwrites the first. Resolve `path_of` on a job thread and copy the returned path.

### C++ Sugar

The [`caliper::Artifacts`](../cpp-sugar.md) wrapper does nothing and tests false when the service is absent. It also hides the `out_digest` buffer.

<!-- fragment: Include the Caliper SDK header. Supply the instrument host, artifact bytes and run ID in a job callback. -->
```cpp
caliper::Artifacts art(host);           // falsy if the app does not vend it
std::string digest = art.put("mnist-model", bytes.data(), bytes.size(), run);
std::string path;
if (art.exists("mnist-model")) {        // digest OR name
    if (const char* raw = art.path_of("mnist-model"))
        path = raw;                     // copy before next call
}
```

## Instrument Process

A job thread sends the name, run ID, and bytes to the app. The app writes the artifact and returns its digest. The app also resolves names and paths. Copy the path before the next call on the same thread.
