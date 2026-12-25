// Native callers share one unbuffered log for the process lifetime.
// A missing path or open failure disables the log.
#include "protocol/base/load_log.h"

std::FILE* const caliper_load::file = caliper_load::open_log();
