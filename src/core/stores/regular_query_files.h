#pragma once

#include <duckdb.hpp>

namespace caliper_host {
inline constexpr const char* kRemoteQueryState = "caliper_remote_query";

// Attach the host file policy before the database starts. The configuration
// owns the file system. Setup uses no shared state and propagates errors.
void configure_query_files(duckdb::DBConfig& config);
}  // namespace caliper_host
