// The graphics thread owns a paired context. Each import remains valid
// through the final frame fence. Unsupported operations return no resource.
#pragma once
#include "compute/device/external_memory.h"
#include <caliper/tensor.h>
#include <array>
#include <string>

namespace caliper::device {

struct Context {
    int index;
    std::array<uint8_t, 16> uuid{};  // the graphics device UUID is 128 bits
    std::shared_ptr<void> owner;
};

class Kernels {
public:
    virtual ~Kernels() = default;
    // A mapped f32 tensor needs a lookup table. A direct RGBA tensor needs none.
    virtual bool write_image(const CaliperTensor& source, const ExternalMemory& image,
                             const uint32_t* lut, float vmin, float vmax, std::string& error) = 0;
};

// The backend owns the native handles and the queue. The adapter owns their
// imports, the stream operations and the optional image program.
class Interop {
public:
    virtual ~Interop() = default;
    virtual CaliperDeviceKind kind() const = 0;
    virtual bool current() = 0;
    virtual bool timelines() const = 0;
    virtual bool images() const = 0;
    virtual std::unique_ptr<Kernels> kernels() = 0;
    virtual std::shared_ptr<void> timeline(void* handle) = 0;
    virtual bool signal(void* semaphore, uint64_t value, void* stream) = 0;
    virtual bool wait(void* semaphore, uint64_t value, void* stream) = 0;
    virtual bool copy(uint64_t dst, uint64_t src, size_t bytes, void* stream) = 0;
    virtual bool copy_and_wait(uint64_t dst, uint64_t src, size_t bytes) = 0;
    virtual std::shared_ptr<void> buffer(void* handle, uint64_t bytes, uint64_t& address) = 0;
    virtual ExternalMemory image(void* handle, uint64_t bytes, int width, int height) = 0;
};

}  // namespace caliper::device
