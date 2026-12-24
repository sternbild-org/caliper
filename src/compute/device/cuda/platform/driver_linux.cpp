#include "compute/device/cuda/platform/driver.h"
#include <dlfcn.h>

namespace caliper_host::cudadrv {
void* lib_open() { return dlopen("libcuda.so.1", RTLD_NOW | RTLD_LOCAL); }
void* lib_sym(void* lib, const char* name) { return dlsym(lib, name); }

}  // namespace caliper_host::cudadrv
