// The caller owns the folder name. The device query needs no shared test state.
#include "compute/device/cuda/cuda_driver.h"
#include <string>

// This part of the view test needs the independent reader and a device
// with page table access. The ordinary copy cases run on either build.
std::string mapped_slot_folder(int ordinal) {
    if (caliper_host::cudadrv::query_device(ordinal).ats_access)
        return CALIPER_CPP_TEST_SCRATCH_DIR;
    return {};
}
