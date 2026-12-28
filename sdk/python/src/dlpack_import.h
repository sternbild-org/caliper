// Import a DLPack capsule on the caller thread without a tensor copy.
// The producer owns the data until consumption. Invalid descriptions throw.
// The caller submits the view and consumes the capsule on either outcome.
#pragma once

#include "dlpack.h"
#include <caliper/tensor.h>

#include <nanobind/nanobind.h>

#include <cstdint>

namespace caliper_py {

// DLPack >= 1.0 managed tensor (the vendored dlpack.h predates it). Layout per
// dlpack.h v1.0: version, manager_ctx, deleter, flags, dl_tensor.
struct CaliperDLPackVersion { uint32_t major, minor; };
struct CaliperDLManagedTensorVersioned {
    CaliperDLPackVersion version;
    void* manager_ctx;
    void (*deleter)(CaliperDLManagedTensorVersioned* self);
    uint64_t flags;
    DLTensor dl_tensor;
};

struct ParsedCapsule {
    DLTensor* dl = nullptr;
    void* managed = nullptr;
    bool versioned = false;
};

ParsedCapsule open_capsule(nanobind::handle cap, const char* what);
void consume_capsule(nanobind::handle cap, const ParsedCapsule& p);
CaliperTensor to_caliper_tensor(const DLTensor& dl, uint64_t extra_offset,
                                uint64_t* out_byte_offset);

}  // namespace caliper_py
