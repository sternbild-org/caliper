#include "bindings.h"

// Metal submissions retain their resources in the command buffer.
void caliper_python::bind_submission_lifetime(nanobind::module_&) {}
