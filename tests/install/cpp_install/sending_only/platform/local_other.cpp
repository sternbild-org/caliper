#include "local.h"

// Only the Linux package exercises a POSIX segment in this consumer.
bool start_local(caliper::Session&) { return true; }
bool check_local(caliper::Session&) { return true; }
