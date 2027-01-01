// Own one test core. A failed assertion must free the process slot for the next case.
// The caller owns the descriptor and callback data.
#pragma once

#include <caliper/embed.h>

#include <memory>

namespace caliper_test {

using CoreOwner = std::unique_ptr<CaliperCore, decltype(&caliper_core_shutdown)>;

inline CoreOwner create_core(const CaliperCoreDesc& desc) {
    return {caliper_core_create(&desc), caliper_core_shutdown};
}

}  // namespace caliper_test
