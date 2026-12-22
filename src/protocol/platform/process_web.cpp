// A browser has no native log or host process. Emscripten supplies a
// process ID for its virtual environment. Neither query changes state.
#include "protocol/base/load_log.h"
#include <unistd.h>

std::FILE* const caliper_load::file = nullptr;
int caliper::platform::process_id() { return getpid(); }
