// Load the resident driver module and borrow its exported functions. The
// loader serializes concurrent calls. Missing modules or symbols return null.
#pragma once

namespace caliper_host::cudadrv {
void* lib_open();
void* lib_sym(void* lib, const char* name);
// Load the run-time compiler that the framework of a script installs. Only the
// Linux package has the producer, thus the other platform has no compiler.
void* open_compiler(const char* name);
}
