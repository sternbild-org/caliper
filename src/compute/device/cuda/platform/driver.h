// Load the resident driver module and borrow its exported functions. The
// loader serializes concurrent calls. Missing modules or symbols return null.
#pragma once

namespace caliper_host::cudadrv {
void* lib_open();
void* lib_sym(void* lib, const char* name);
}
