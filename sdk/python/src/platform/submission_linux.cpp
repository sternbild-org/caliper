#include "bindings.h"

namespace nb = nanobind;
void caliper_python::bind_submission_lifetime(nb::module_& m) {
    // The driver could not confirm completion. Keep the submission and all
    // its owners alive until process exit, including during Python teardown.
    m.def("_pin_failed_cuda_work", [](nb::handle work) { Py_INCREF(work.ptr()); });
}
