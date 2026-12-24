// Windows uses DuckDB's native file system. The POSIX descriptor device
// is unavailable on this host.
#include "core/stores/regular_query_files.h"

void caliper_host::configure_query_files(duckdb::DBConfig&) {}
