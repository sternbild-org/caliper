#pragma once
#include <nanobind/nanobind.h>
#include <nanobind/stl/array.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/pair.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/tuple.h>
#include <nanobind/stl/vector.h>

#include "protocol/caliper_codes.gen.h"
#include "dlpack.h"
#include "compute/producer/caliper_producer.h"
#include "compute/producer/caliper_producer_derive.h"

#include "compute/device/device_adapter.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <cstdlib>
#include <map>
#include <limits>
#include <memory>
#include <mutex>
#include <thread>
#include <stdexcept>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace nb = nanobind;

// DLPack >= 1.0 managed tensor, as in _native.mm (the vendored dlpack.h predates it).
struct ProducerDLPackVersion { uint32_t major, minor; };
struct ProducerDLManagedTensorVersioned {
    ProducerDLPackVersion version;
    void* manager_ctx;
    void (*deleter)(ProducerDLManagedTensorVersioned* self);
    uint64_t flags;
    DLTensor dl_tensor;
};

namespace {

PyObject* g_error_type = nullptr;   // caliper._producer.ProducerError

[[noreturn]] void raise(caliper_producer_status s, caliper_producer_error& e) {
    const std::string code = e.code ? e.code : caliper_codes::kProgramUnavailable;
    const std::string message = e.message ? e.message : "The producer runtime refused the call.";
    const uint32_t line = e.line, column = e.column;
    caliper_producer_error_free(&e);
    PyObject* args = Py_BuildValue("(ssIIi)", code.c_str(), message.c_str(), line, column, int(s));
    PyErr_SetObject(g_error_type, args);
    Py_XDECREF(args);
    throw nb::python_error();
}

[[noreturn]] void raise(caliper_producer_status s, const char* code, const std::string& message) {
    caliper_producer_error e{};
    e.code = code;
    e.message = static_cast<char*>(std::malloc(message.size() + 1));
    if (e.message) std::memcpy(e.message, message.c_str(), message.size() + 1);
    raise(s, e);
}

const DLTensor* tensor_of_capsule(nb::handle cap) {
    PyObject* o = cap.ptr();
    if (PyCapsule_IsValid(o, "dltensor"))
        return &static_cast<DLManagedTensor*>(PyCapsule_GetPointer(o, "dltensor"))->dl_tensor;
    if (PyCapsule_IsValid(o, "dltensor_versioned")) {
        auto* m = static_cast<ProducerDLManagedTensorVersioned*>(PyCapsule_GetPointer(o, "dltensor_versioned"));
        if (m->version.major > 1) return nullptr;
        return &m->dl_tensor;
    }
    return nullptr;
}

bool dtype_of(const DLDataType& t, uint32_t* out, uint32_t* item) {
    if (t.lanes != 1) return false;
    struct Row { uint8_t code, bits; uint32_t dtype; } const rows[] = {
        {kDLFloat, 32, CALIPER_PRODUCER_F32}, {kDLFloat, 16, CALIPER_PRODUCER_F16},
        {kDLBfloat, 16, CALIPER_PRODUCER_BF16}, {kDLInt, 32, CALIPER_PRODUCER_I32},
        {kDLUInt, 32, CALIPER_PRODUCER_U32}, {kDLInt, 64, CALIPER_PRODUCER_I64}, {kDLUInt, 8, CALIPER_PRODUCER_U8},
        {kDLUInt, 16, CALIPER_PRODUCER_U16}};
    for (const Row& r : rows)
        if (t.code == r.code && t.bits == r.bits) {
            *out = r.dtype;
            *item = r.bits / 8;
            return true;
        }
    return false;
}

uint32_t output_kind_of(const std::string& kind) {
    if (kind == "geometry") return CALIPER_PRODUCER_GEOMETRY;
    if (kind == "pixels") return CALIPER_PRODUCER_PIXELS;
    if (kind == "tensor") return CALIPER_PRODUCER_TENSOR;
    return 0;
}

}  // namespace
