// The Windows C runtime reads the process ID without mutable caller state.
// Environment writes affect all threads. Call them only during setup.
#include "protocol/platform/process.h"

#include <process.h>
#include <cstdlib>

namespace caliper::platform {
char path_list_separator() { return ';'; }
int process_id() { return _getpid(); }
const char* home_variable() { return "USERPROFILE"; }
int set_environment(const char* key, const char* value) {
    return _putenv_s(key, value ? value : "");
}
}  // namespace caliper::platform
