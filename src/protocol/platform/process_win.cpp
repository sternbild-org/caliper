// The Windows C runtime reads the process ID without mutable caller state.
// Environment writes affect all threads. Call them only during setup.
#include "protocol/platform/process.h"

#include <process.h>
#include <cstdlib>

namespace caliper::platform {
int process_id() { return _getpid(); }
int set_environment(const char* key, const char* value) {
    return _putenv_s(key, value ? value : "");
}
}  // namespace caliper::platform
