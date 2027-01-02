#pragma once
// Explicit DuckDB resource limits for the host's three stores,
// applied to the DBConfig each store opens with. The numbers — a rule
// over this machine's RAM and cores — and the environment overrides live in
// duckdb_sizing.h, which carries no DuckDB type.
//
// Header-only, included by the three store .cpp files ONLY: no DuckDB type
// may reach a public header (the pimpl seam, CMakeLists.txt "DuckDB is a host
// implementation detail").
#include "core/stores/duckdb_sizing.h"

#include <duckdb.hpp>

#include <string>

namespace caliper_host {

// The stores and the workspace loader use the same fallback for a memory
// limit that DuckDB rejects. Only the stores set the thread count here.
inline void duckdb_apply_resolved_limits(const char* store,
                                         const char* threads_env,
                                         const char* memory_env,
                                         const DuckDBSizing& sizing,
                                         duckdb::DBConfig& cfg) {
    duckdb_apply_resolved_limits(
        store, threads_env, memory_env, sizing,
        [&](int64_t n) { cfg.SetOptionByName("threads", duckdb::Value::BIGINT(n)); },
        [&](const std::string& m) { cfg.SetOptionByName("memory_limit", duckdb::Value(m)); });
}

} // namespace caliper_host
