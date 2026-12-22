#pragma once
#include <nanobind/nanobind.h>

namespace caliper_python {
void bind_device_probe(nanobind::module_& module);
void bind_submission_lifetime(nanobind::module_& module);
}
