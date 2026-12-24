// Load the system driver only. Windows owns the module until process exit.
// Lookup failures return null and concurrent readers share the module.
#include "compute/device/cuda/platform/driver.h"
#include <windows.h>

namespace caliper_host::cudadrv {
void* lib_open() {
    return LoadLibraryExW(L"nvcuda.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
}

void* lib_sym(void* lib, const char* name) {
    return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(lib), name));
}

void* open_compiler(const char*) { return nullptr; }
}  // namespace caliper_host::cudadrv
