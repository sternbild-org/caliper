// Device operations return an error on refusal. Adapters are process singletons.
// The caller serializes each segment and retains its owner through the last read.
#pragma once

#include "compute/device/interop.h"
#include "compute/devices_gen.h"

#include <caliper/tensor.h>
#include <array>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace caliper::device {

// A host alias addresses bytes without a device driver.
inline constexpr auto host_kind = CALIPER_DEV_CPU;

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

struct Capabilities {
    bool shared_segments;  // a browser cannot open another process's storage
    bool wraps_in_place;
    bool stream_ordered;
    // Diagnostics use the native object name when a caller passes a buffer.
    const char* buffer_name = "data pointer";
    const char* device_name = "CPU";
    bool registered_storage = false;  // pages that the host and the device both address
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
// supplies the byte span of the view.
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
    std::function<bool()> admitted;  // a process reader must still hold its connection
};

// The run-time compiler that the script's framework installed. Code of another
// major version can need a newer driver than the framework itself.
struct KernelCompiler {
    std::string library;  // its file, empty for the library of the system
    int major = 0;        // the vendor version of the framework, 0 accepts each one
};

// One buffer argument, as the generated kernel text declares it.
struct KernelBuffer {
    uint64_t address;
    uint64_t bytes;  // the length of the view, which the kernel checks each index against
};

// Unavailable names an absent compiler. After Refused nothing ran, and the
// next call can succeed. After Lost each later call of the process fails.
enum class KernelStatus { Done, Unavailable, Refused, Lost };

// Compute kernels in the script's own device context and on a stream of their
// own. The process keeps the code of each text. Only compile() is free of the
// context, thus any thread can prepare a kernel for the thread of the script.
class Kernels {
public:
    virtual ~Kernels() = default;
    virtual KernelStatus compile(const std::string& text, std::string& error) = 0;
    virtual std::shared_ptr<void> load(const std::string& text, std::string& error) = 0;
    // One block for each workgroup, with all its invocations on the first axis.
    virtual KernelStatus launch(void* kernel, const std::array<uint32_t, 3>& workgroups, uint32_t invocations,
                                const std::vector<KernelBuffer>& buffers, std::string& error) = 0;
    // Ends every launch since the last wait and gives their time on the device,
    // negative without a time.
    virtual KernelStatus wait(double* milliseconds, std::string& error) = 0;
};

class DeviceAdapter {
public:
    virtual ~DeviceAdapter() = default;
    virtual CaliperDeviceKind kind() const = 0;
    virtual std::vector<Info> probe() const = 0;
    virtual Capabilities capabilities(int index) const = 0;

    // Pointer-based devices have no object to retain. Object-based devices
    // resolve the caller's device, the buffer's device or the system default.
    virtual uint32_t allocation_handle() const { return 0; }
    virtual NativeDevice native_device(void*, void*) const { return {}; }
    virtual std::unique_ptr<Segment> allocate(uint64_t bytes, void* device, std::string& error) = 0;

    virtual std::unique_ptr<Segment> create_segment(const SegmentSpec&, std::string& error) = 0;
    virtual std::unique_ptr<Segment> open_segment(const SegmentSpec&, std::string& error) = 0;
    virtual std::unique_ptr<Segment> wrap_tensor(const TensorMemory&, std::string& error) = 0;
    virtual std::unique_ptr<Read> read(const Segment&, const ReadSpec&, std::string& error) = 0;

    // A backend without a matching import needs a host copy. Both buffers
    // must cover the segment's byte span, as in the producer storage calls.
    virtual bool copy_to_host(const Segment&, void* destination, std::string& error) = 0;
    // Registered storage is optional. An object buffer needs none.
    virtual std::shared_ptr<Storage> open_storage(int, std::string& error) {
        error = "This adapter has no registered storage.";
        return {};
    }
    virtual std::shared_ptr<Kernels> open_kernels(int, const KernelCompiler&, std::string& error) {
        error = "This adapter runs no kernels.";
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
    // A driver can end a graph capture of the script at a call of another thread.
    // After this function, the calls of its thread leave each capture whole.
    virtual void permit_captures() const {}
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

}  // namespace caliper::device
