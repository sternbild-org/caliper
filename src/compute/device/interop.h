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

// Graphics exports a buffer, image or event. Each import owns its native
// mapping and device lifetime. The consumer sees only the operations of the
// resource. A null queue requests a synchronous transfer.
struct SharedBuffer {
    virtual ~SharedBuffer() = default;
    virtual void* data() const = 0;
    virtual bool write(const void* source, size_t bytes, void* queue) = 0;
};

struct SharedEvent {
    virtual ~SharedEvent() = default;
    virtual bool signal(uint64_t value, void* queue) = 0;
    virtual bool wait(uint64_t value, void* queue) = 0;
};

struct SharedImage {
    virtual ~SharedImage() = default;
    virtual bool write(const CaliperTensor&, const uint32_t* lut,
                       float vmin, float vmax, std::string& error) = 0;
};

class Interop {
public:
    virtual ~Interop() = default;
    virtual CaliperDeviceKind kind() const = 0;
    virtual bool current() = 0;
    virtual bool supports_events() const = 0;
    virtual bool supports_images() const = 0;
    virtual std::shared_ptr<SharedEvent> import_event(void* handle) = 0;
    virtual std::shared_ptr<SharedBuffer> import_buffer(void* handle, uint64_t bytes) = 0;
    virtual std::shared_ptr<SharedImage> import_image(void* handle, uint64_t bytes, int width, int height) = 0;
};

}  // namespace caliper::device
