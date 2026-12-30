// Resolves the GPU producer API for Caliper C++.
#pragma once
#include "compute/producer/caliper_producer.h"
#include "compute/producer/caliper_producer_derive.h"
#include <string>

namespace caliper::detail {
struct ProducerApi {
    void* lib = nullptr;
    uint32_t (*abi_version)(void) = nullptr;
    caliper_producer_status (*create)(void*, caliper_producer**, caliper_producer_error*) = nullptr;
    caliper_producer_status (*import_tensor)(caliper_producer*, const caliper_producer_tensor*, uint32_t*,
                                             caliper_producer_error*) = nullptr;
    void (*release)(caliper_producer*, uint32_t) = nullptr;
    caliper_producer_status (*compile)(caliper_producer*, const caliper_producer_program_desc*, uint32_t*,
                                       caliper_producer_error*) = nullptr;
    caliper_producer_status (*prepare)(void*, const char*, size_t, const char*,
                                       caliper_producer_error*) = nullptr;
    caliper_producer_status (*rebind)(caliper_producer*, uint32_t, uint32_t, uint32_t,
                                      caliper_producer_error*) = nullptr;
    caliper_producer_status (*run)(caliper_producer*, const uint32_t*, size_t, const caliper_producer_frame*,
                                   caliper_producer_pass*, caliper_producer_error*) = nullptr;
    caliper_producer_status (*read_output)(caliper_producer*, uint32_t, const char*, caliper_producer_output*,
                                           caliper_producer_error*) = nullptr;
    caliper_producer_status (*set_params)(caliper_producer*, uint32_t, const caliper_producer_param*, size_t,
                                          caliper_producer_error*) = nullptr;
    caliper_producer_status (*read_status)(caliper_producer*, uint32_t,
                                           caliper_producer_program_status*) = nullptr;
    void (*remove)(caliper_producer*, uint32_t) = nullptr;
    void (*destroy)(caliper_producer*) = nullptr;
    size_t (*reaping)(void) = nullptr;
    void (*error_free)(caliper_producer_error*) = nullptr;
    caliper_producer_status (*compile_derive)(caliper_producer*, const caliper_producer_derive_desc*, uint32_t*,
                                              caliper_producer_error*) = nullptr;
    caliper_producer_status (*read_resource)(caliper_producer*, uint32_t, const char*, caliper_producer_output*,
                                             caliper_producer_error*) = nullptr;
    void* (*buffer_contents)(void*) = nullptr;
    uint64_t (*buffer_length)(void*) = nullptr;
};

// Populate a complete API with the expected ABI, or return a diagnostic.
bool resolve_producer(ProducerApi& result, std::string* err_out);
}
