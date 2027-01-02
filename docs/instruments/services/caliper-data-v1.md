# caliper.data.v1

The service runs SQL over the embedded analytical store of Caliper App. Datasets are named, shared resources, and results cross Instrument ABI as **Arrow C streams**. Service id: `caliper.data.v1`.

## Calls

<!-- c-api calls sdk/instrument/include/caliper/services/data_v1.h -->

## Ids

<!-- c-api ids sdk/instrument/include/caliper/services/data_v1.h -->

## Semantics

The query engine is the embedded DuckDB of Caliper App. Results cross the contract as [**Arrow C streams**](../tensor-and-arrow-headers.md#arrow-header), so no DuckDB or Arrow C++ type appears in the frozen header. The service has four entry points, and a **job thread** can call all of them. A statement with no result rows succeeds with an empty stream. An `INSERT` can return a count or rows. The app wraps a registered `uri` in a view, and it splices the dataset `name` into SQL. A name that is not a SQL identifier (`[A-Za-z_][A-Za-z0-9_]*`) is thus refused, which also guards against injection.

### Stream Ownership Protocol

Read this section before you drain a stream.

On success, Caliper App returns a **live** `ArrowArrayStream`. The **caller drains it** with `get_schema`, then `get_next` until the end. The caller **MUST call `out->release(out)` exactly once** when done. Release sets the callback to NULL, and a stream whose `release` is NULL is already empty.

`get_next` signals the **end of stream** with an array whose own `release` is NULL (an empty array). It does not signal the end with an error, so stop there.

`query` and `open_dataset` **fully materialize** the result before they return, and the stream owns those rows. Thus draining a stream **never touches the DuckDB connection**. One job thread can drain a result while another thread issues a new `query`, with no lock contention.

### Threading and Errors

`query`, `register_dataset` and `open_dataset` serialize on one internal lock, the same model as [artifacts](caliper-artifacts-v1.md#threading-and-string-lifetime) and metrics. The lock serves the calls in the order in which they come. `last_error()` is **thread-local**, so each thread sees only the error of its own last failing call. If the store fails to open at start-up, Caliper App still vends the service, but every call returns `false` with a `last_error()`.

### Persistence and Rebuilds

The store is the file `data.duckdb` in the app-data folder. DuckDB writes every ordinary table in it to disk through its write-ahead log. This suits a dataset that you register once. It does not suit a table that an instrument rebuilds several times a second to show live state, because each `CREATE OR REPLACE TABLE` appends to the log and grows the catalog. As a result, the cost of a rebuild grows over a session.

Build live-visualization tables as `TEMP` tables instead:

```sql
--8<-- "tests/support/fixtures/embed_points.sql"
```

A `TEMP` table lives in memory, and nothing reaches the log. An in-process host keeps one connection, thus every later call from any thread sees a `TEMP` table until Caliper App exits. Each [instrument process](#instrument-process) uses its own connection, thus its `TEMP` tables stay on that connection and disappear when that process exits. Use an ordinary table only for data that must outlive the session.

Run the rebuild on a thread that the instrument owns, never on the frame thread. A query is file and catalog work with a cost that differs by platform, and a slow query on the frame thread stalls every window. See [Frame Loop](../../introduction/architecture.md#frame-loop).

### Resource Limits

Caliper App runs three DuckDB stores: `data.duckdb` for this service, `metrics.duckdb` for [`caliper.metrics.v1`](caliper-metrics-v1.md), and the [`caliper.artifacts.v1`](caliper-artifacts-v1.md) index. Each store opens with its own thread count and memory limit. DuckDB's defaults would give every instance all hardware threads and 80% of RAM. The metrics and artifacts pages link here for these limits.

**Defaults.** The app computes them from the physical RAM and core count when a store opens:

<!-- BEGIN generated native_tables store limits -->
| Store | RAM Share | Memory Range (Decimal MB/GB) | Thread Share | Thread Range |
|---|---|---|---|---|
| `metrics` | 2% of RAM | 512 MB to 4 GB | `cores / 4` | 1 to 4 |
| `artifacts` | 1% of RAM | 256 MB to 2 GB | `cores / 16` | 1 to 2 |
| `data` | 25% of RAM | 2 GB to 32 GB | `cores / 2` | 2 to 16 |
<!-- END generated native_tables store limits -->

MB and GB are DuckDB's decimal units (10⁶ and 10⁹ bytes), and the core division rounds down. If the app cannot read the RAM or the core count, the lower bound applies. On a 64 GiB, 18-core Mac, the data store gets 17179MB and 9 threads, metrics gets 1374MB and 4 threads, and artifacts gets 687MB and 1 thread. Without a RAM override, the Linux capacity estimate uses the smallest known limit from physical RAM and the cgroup v2 hierarchy. It uses the hardware thread count for CPU capacity. In a constrained container, set the overrides below.

The memory limit caps DuckDB's buffer manager and reserves nothing up front. A query that needs more memory than the limit spills to DuckDB's temporary directory beside the database file.

**Overrides.** The app reads these environment variables when each store opens:

<!-- BEGIN generated registry env CALIPER_DUCKDB -->
| Variable | Effect |
|---|---|
| `CALIPER_DUCKDB_THREADS` | Sets the DuckDB thread count from `1` to `1024` for all three stores instead of the machine-scaled default. |
| `CALIPER_DUCKDB_MEMORY_LIMIT` | Sets the DuckDB memory limit such as `4GB` for all three stores instead of the machine-scaled default. |
| `CALIPER_DUCKDB_METRICS_THREADS` | Sets the DuckDB thread count from `1` to `1024` for `metrics.duckdb` and overrides `CALIPER_DUCKDB_THREADS`. |
| `CALIPER_DUCKDB_METRICS_MEMORY_LIMIT` | Sets the DuckDB memory limit for `metrics.duckdb` and overrides `CALIPER_DUCKDB_MEMORY_LIMIT`. |
| `CALIPER_DUCKDB_DATA_THREADS` | Sets the DuckDB thread count from `1` to `1024` for `data.duckdb` and overrides `CALIPER_DUCKDB_THREADS`. |
| `CALIPER_DUCKDB_DATA_MEMORY_LIMIT` | Sets the DuckDB memory limit for `data.duckdb` and overrides `CALIPER_DUCKDB_MEMORY_LIMIT`. |
| `CALIPER_DUCKDB_ARTIFACTS_THREADS` | Sets the DuckDB thread count from `1` to `1024` for `artifacts.duckdb` and overrides `CALIPER_DUCKDB_THREADS`. |
| `CALIPER_DUCKDB_ARTIFACTS_MEMORY_LIMIT` | Sets the DuckDB memory limit for `artifacts.duckdb` and overrides `CALIPER_DUCKDB_MEMORY_LIMIT`. |
<!-- END generated registry env CALIPER_DUCKDB -->

In the three service stores, the per-store variable wins, then `CALIPER_DUCKDB_THREADS` or `CALIPER_DUCKDB_MEMORY_LIMIT`, then the computed default. For `workspace.duckdb`, the caller sets the thread count and ignores the thread variables. When the caller supplies no memory limit, `workspace.duckdb` reads `CALIPER_DUCKDB_DATA_MEMORY_LIMIT`, then `CALIPER_DUCKDB_MEMORY_LIMIT`, then its computed default.

An empty variable counts as unset. An invalid value falls back to the computed default, not to the other variable. A thread count outside 1 to 1024 is invalid, and so is a size that DuckDB rejects. The app prints one line on stderr, and the store still opens:

<!-- output: Caliper App DuckDB thread configuration diagnostic. -->
```
[duckdb] DATA: ignoring threads override "lots" (want an integer 1..1024); using 9
```

This example caps metrics and artifacts at 1 GB and gives the data store 8 GB:

<!-- recipe -->
```bash
CALIPER_DUCKDB_MEMORY_LIMIT=1GB CALIPER_DUCKDB_DATA_MEMORY_LIMIT=8GB ./cmake-build-release/caliper
```

### C++ Sugar

The [`caliper::Data`](../cpp-sugar.md) wrapper is falsy-inert when Caliper App does not vend the service. It exposes the raw stream interface and one helper, `drain_numeric`. This helper drains an all-numeric result into column-major `double` values **and releases the stream**, so simple consumers never touch Arrow buffers:

<!-- fragment: Use an instrument callback with its host and the Caliper SDK and Arrow declarations. Insert rows into `embed_points` in the same store before the second query. -->
```cpp
caliper::Data data(host);                       // falsy if the app does not vend it
// DDL returns an empty stream, and INSERT returns a count or rows. Release the returned stream:
ArrowArrayStream ddl{};
if (data.query("CREATE OR REPLACE TABLE embed_points(label INT, x REAL, y REAL, z REAL)", &ddl)
    && ddl.release)
    ddl.release(&ddl);
ArrowArrayStream s{};
std::vector<std::string> names;
std::vector<std::vector<double>> cols;
if (data.query("SELECT label, AVG(x), AVG(y), AVG(z) FROM embed_points GROUP BY label", &s))
    caliper::Data::drain_numeric(&s, &names, &cols);   // releases s for you
```

## Instrument Process

A job thread sends SQL or a dataset name to the app. The app owns the database and the dataset registry. It returns the schema and record batches in an Arrow IPC stream. A query returns `app.instrument_process_result_limit` in `last_error` if its conversion buffers or encoded result exceed the message limit.

The app interrupts an active query when the child disconnects or the call times out. A service call times out after 10 seconds, and the instrument process then stops with a process fault. This also applies to a valid slow query and to a wait for a store lock that another instrument holds. Keep each query from an instrument process short. Local file reads and writes from an instrument process require regular files, thus a `COPY TO '/dev/null'` is refused as a pipe read is. This rule also applies to files behind views and dataset names. An instrument process refuses SQL text over 64 KiB before it sends the query. The caller releases the Arrow C stream after use.

Each instrument process uses its own connection to the app database. Committed tables and datasets are available to other connections. Temporary tables and their datasets stay on the connection that created them. If the process exits with an open transaction, the app rolls it back. If the app cannot encode the result of an insert, update, or delete, it rolls back the transaction. If the connection ends after commit, check the stored data before you retry a write.

A SQL batch returns the first table result, as it does on a local connection. The same byte limit applies to that table. In autocommit mode, the app commits batch writes after it encodes the result. A statement error rolls back that batch.

Send each explicit transaction command in a separate call. A commit inside a batch could persist a write before the app checks the result size. Thus the app refuses any multi-statement batch with a transaction command before it runs any statement, and `query` returns `false`.
