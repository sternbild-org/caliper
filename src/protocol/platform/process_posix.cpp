// POSIX process identity and environment layout. No allocation survives the
// call and independent readers can query the process at the same time.
#include "protocol/platform/paths.h"
#include "protocol/platform/process.h"

#include <unistd.h>
#include <cstdlib>

namespace caliper::platform {
char path_list_separator() { return ':'; }
int process_id() { return getpid(); }
const char* home_variable() { return "HOME"; }
int set_environment(const char* key, const char* value) {
    return value ? setenv(key, value, 1) : unsetenv(key);
}
std::filesystem::path venv_python() { return "bin/python"; }
}  // namespace caliper::platform
