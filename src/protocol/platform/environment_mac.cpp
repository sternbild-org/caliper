// Borrow the process environment for a child launch. The caller copies
// the entries before any other thread can change them.
#include "protocol/platform/paths.h"
#include <crt_externs.h>
namespace caliper::platform {
char** environment() { return *_NSGetEnviron(); }
}
