// Device operations return an error on refusal. Adapters are process singletons.
// The caller serializes each segment and retains its owner through the last read.
#pragma once

#include "compute/device/interop.h"
#include "compute/devices_gen.h"

#include <caliper/tensor.h>
#include <functional>
#include <optional>
#include <string>
#include <stdexcept>
#include <vector>

namespace caliper::device {

// The local framework starts on the first visible device. The display and
// telemetry must follow its ordinal even when the driver reorders devices.
inline constexpr int first_visible = 0;

constexpr int dlpack_type(CaliperDeviceKind kind) {
    const auto* row = description(kind);
    return row ? row->dlpack : 0;  // DLPack reserves zero outside DLDeviceType
}

struct Info {
    int index;
    std::string name;
    uint64_t total_bytes;
    uint64_t free_bytes_hint;  // device.v1 uses zero when the driver cannot report it
    bool unified_memory;
    uint64_t max_buffer_bytes = 0;  // zero when the driver reports only heap capacity
};

// Each counter can fail independently. Absence and a measured zero differ.
struct Telemetry {
    std::optional<float> utilization_percent;
    std::optional<float> temperature_c;
    std::optional<float> power_w;
};

struct Sensors {
    virtual ~Sensors() = default;
    virtual Telemetry sample() = 0;
};

struct Capabilities {
    bool shared_segments;  // a browser cannot open another process's storage
    bool wraps_in_place;
    bool stream_ordered;
    // Diagnostics use the native object name when a caller passes a buffer.
    const char* buffer_name = "data pointer";
    const char* device_name = "CPU";
    bool sensors = false;  // Only adapters with a driver interface can report measurements.
    bool registered_storage = false;  // object buffers need no allocation registry
};

struct Storage;

struct NativeDevice {
    std::shared_ptr<void> handle;
    uint64_t identity = 0;  // no registry identity for host pointers
    std::string name;
};

// A live session can reserve the file before it publishes a name. It owns
// the descriptor and locks. The adapter owns only the resulting mapping.
struct SegmentFile {
    int descriptor;
    int failure = 0;  // system error for the session's allocation diagnostic
};

struct SegmentSpec {
    std::string name;  // a file-backed session publishes its own name
    uint64_t bytes;
    int index;
    SegmentFile* file = nullptr;  // named storage unless a session lends a file
    void* device = nullptr;       // a viewer can require its own native device
};

// DLPack data is the storage base. The binding checks shape and strides and
// supplies the byte span of the view. A pool can reuse an address across generations.
struct TensorMemory {
    int dlpack;
    int index;
    void* data;
    uint64_t byte_offset;
    uint64_t bytes;
    std::shared_ptr<void> owner;
};

struct Segment {
    ExternalMemory memory;
    void* data;          // DLPack address or object, which can differ from the graphics handle
    void* host_pointer;  // CPU address of the view, null for device-only storage
    uint64_t offset;     // view within the external allocation
    uint64_t bytes;
    int index = 0;  // single-domain host, overridden for a stream submission
};

enum class ReadStatus { Pending, Complete, Failed };

class Read {
public:
    // Destruction drains outstanding work before it releases the slot owner.
    virtual ~Read() = default;
    virtual ReadStatus poll() = 0;
    virtual bool wait() = 0;
};

struct ReadSpec {
    ExternalSync ready;  // producer completion
    void* stream;        // consumer queue, null for synchronous reads
    // Submit after the producer fence. The returned Read covers all submitted work.
    std::function<bool(const Segment&, void* stream)> submit;
    std::function<bool()> admitted;  // process readers must still hold their reader lock
};

class DeviceAdapter {
public:
    virtual ~DeviceAdapter() = default;
    virtual CaliperDeviceKind kind() const = 0;
    virtual std::vector<Info> probe() const = 0;
    virtual Capabilities capabilities(int index) const = 0;
    // The sampler owns the sensor handles until it stops. An adapter without
    // driver counters or a device at this ordinal returns an empty handle.
    virtual std::unique_ptr<Sensors> open_sensors(int) const { return {}; }

    // Pointer-based devices have no object to retain. Object-based devices
    // resolve the caller's device, the buffer's device or the system default.
    virtual uint32_t allocation_handle(const void*) const { return 0; }
    virtual NativeDevice native_device(void*, void*) const { return {}; }
    virtual std::unique_ptr<Segment> allocate(uint64_t bytes, void* device, std::string& error) = 0;

    virtual std::unique_ptr<Segment> create_segment(const SegmentSpec&, std::string& error) = 0;
    virtual std::unique_ptr<Segment> open_segment(const SegmentSpec&, std::string& error) = 0;
    virtual std::unique_ptr<Segment> wrap_tensor(const TensorMemory&, std::string& error) = 0;
    virtual std::unique_ptr<Read> read(const Segment&, const ReadSpec&, std::string& error) = 0;

    // A backend without a matching import needs a host copy. Both buffers
    // must cover the segment's byte span, as in the producer storage calls.
    virtual bool copy_to_host(const Segment&, void* destination, std::string& error) = 0;
    // Registered pools are optional. Object buffers already carry their owner.
    virtual std::shared_ptr<Storage> open_storage(int, std::string& error) {
        error = "This adapter has no registered producer pool.";
        return {};
    }
    virtual std::unique_ptr<Context> activate(int, std::string& error) {
        error = "This device has no stream context.";
        return {};
    }
    virtual std::shared_ptr<void> create_stream(std::string& error) {
        error = "This device has no stream.";
        return {};
    }
    virtual std::unique_ptr<Interop> pair(const uint8_t*) { return {}; }
};

// An ABI kind can exist on a platform without its adapter.
DeviceAdapter* find(CaliperDeviceKind kind);

inline DeviceAdapter* from_dlpack(int type) {
    for (const auto& row : device_kinds)
        if (row.dlpack == type) return find(row.kind);
    return nullptr;
}

// Only requests without a device kind use capability selection. A registry
// order cannot decide which driver may interpret a caller's opaque handle.
inline DeviceAdapter* select(unsigned mechanisms, std::string& error) {
    DeviceAdapter* match = nullptr;
    for (const auto& row : device_kinds) {
        if (!row.supports(mechanisms)) continue;
        auto* adapter = find(row.kind);
        if (!adapter) continue;
        if (match) {
            error = "Multiple device adapters match. Specify the device kind.";
            return nullptr;
        }
        match = adapter;
    }
    if (!match) error = "No compiled device adapter provides the requested access.";
    return match;
}

inline DeviceAdapter& require_adapter(unsigned mechanisms) {
    std::string error;
    auto* adapter = select(mechanisms, error);
    if (!adapter) throw std::runtime_error(error);
    return *adapter;
}

inline DeviceAdapter* local_storage(std::string& error) {
    // A host mapping suffices when no compiled adapter exports native buffers.
    for (const auto& row : device_kinds)
        if (row.supports(Export::NativeBuffer) && find(row.kind))
            return select(Export::NativeBuffer, error);
    return find(CALIPER_DEV_CPU);
}

inline std::unique_ptr<Interop> pair(const uint8_t* uuid, std::string& error) {
    std::unique_ptr<Interop> result;
    for (const auto& row : device_kinds) {
        if (!row.supports(Export::SharedHandle)) continue;
        auto* adapter = find(row.kind);
        auto match = adapter ? adapter->pair(uuid) : nullptr;
        if (!match) continue;
        if (result) {
            error = "Multiple device adapters match this graphics device.";
            return {};
        }
        result = std::move(match);
    }
    return result;
}

inline std::unique_ptr<Segment> wrap(const CaliperTensor& t, uint64_t offset,
                                     uint64_t bytes, std::string& error) {
    auto* adapter = find(t.device);
    if (!adapter) {
        error = "No adapter for this tensor device.";
        return {};
    }
    return adapter->wrap_tensor({dlpack_type(t.device), t.device_index, t.data, offset, bytes, {}}, error);
}

// A C view lends host bytes or an object buffer. A stream address alone
// cannot identify the graphics allocation or order a read of its contents.
inline DeviceAdapter* view_adapter(CaliperDeviceKind kind) {
    const auto* row = description(kind);
    return row && (kind == CALIPER_DEV_CPU || row->supports(Export::NativeBuffer)) ? find(kind) : nullptr;
}

// Only the public C entry points lack an allocation descriptor. A host wrap
// folds the offset into the pointer. A native object keeps its byte offset.
inline bool view_memory(const CaliperTensor& tensor, const ExternalMemory* source,
                        uint64_t& offset, uint64_t bytes, ExternalMemory& memory, std::string& error) {
    if (source) {
        // A slot can occupy less than its backing allocation. A cached import
        // must never grant access to bytes outside the published window.
        if (!source->handle || source->handle != tensor.data ||
            offset > source->size || bytes > source->size - offset) {
            error = "The tensor lies outside the snapshot allocation.";
            return false;
        }
        memory = *source;
    } else {
        auto view = wrap(tensor, offset, bytes, error);
        if (!view) return false;
        memory = std::move(view->memory);
        offset = view->offset;
    }
    // A transient object cannot back a retained import. Only host bytes can
    // take the call-scoped copy path.
    if (tensor.device == CALIPER_DEV_CPU && memory.kind == ExternalKind::HostMemory) return true;
    auto* adapter = view_adapter(tensor.device);
    if (adapter && memory.kind == ExternalKind::NativeBuffer && !memory.transient &&
        adapter->allocation_handle(memory.handle_type)) return true;
    error = "The snapshot handle does not match the tensor device.";
    return false;
}

}  // namespace caliper::device
