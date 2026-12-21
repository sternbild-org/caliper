#include "compute/device/host/host.h"

#include <cstring>
#include <new>
#include <utility>

namespace caliper::device {
namespace host {
namespace {

// The public device service assigns index zero to the single CPU domain.
constexpr int cpu = 0;

class Completed final : public Read {
public:
    explicit Completed(std::shared_ptr<void> owner) : owner_(std::move(owner)) {}
    ReadStatus poll() override { return ReadStatus::Complete; }
    bool wait() override { return true; }

private:
    std::shared_ptr<void> owner_;  // a completed frame can still hold a slot claim
};

std::unique_ptr<Segment> segment(const SegmentSpec& spec, bool create, std::string& error) {
    // Exactly one owner supplies the backing. A named segment crosses a C
    // string boundary and must not alias another name through a null byte.
    if (spec.index != cpu || (spec.file ? !spec.name.empty() || spec.file->descriptor < 0
                                        : spec.name.empty() || spec.name.find('\0') != std::string::npos) ||
        !spec.bytes || spec.bytes > SIZE_MAX) {
        error = "Invalid host segment name, size or device.";
        return {};
    }
    auto owner = map(spec, create, error);
    if (!owner) return {};
    auto result = std::make_unique<Segment>();
    result->data = result->host_pointer = result->memory.handle = owner.get();
    result->bytes = result->memory.size = spec.bytes;
    result->memory.owner = std::move(owner);
    return result;
}

}  // namespace

std::vector<Info> Host::probe() const {
    // The OS budget owns the RAM figure. The CPU has no separate device heap.
    return {{cpu, "CPU", 0, 0, true}};
}

Capabilities Host::capabilities(int index) const {
    return {index == cpu && shared_segments(), index == cpu, false};
}

std::unique_ptr<Segment> Host::allocate(uint64_t bytes, void*, std::string& error) {
    ExternalMemory memory;
    if (bytes && bytes <= SIZE_MAX) {
        memory.owner = {new (std::nothrow) unsigned char[bytes], std::default_delete<unsigned char[]>()};
        memory.handle = memory.owner.get();
        memory.size = bytes;
    }
    return import_memory(memory, cpu, error, nullptr);
}

std::unique_ptr<Segment> Host::import_memory(const ExternalMemory& memory, int index,
                                             std::string& error, void*) {
    // A host import must keep its pages valid until the last reader releases them.
    if (index != cpu || memory.kind != ExternalKind::HostMemory || !memory.handle ||
        !memory.owner || !memory.size || memory.size > SIZE_MAX) {
        error = "Expected a retained host allocation.";
        return {};
    }
    auto result = std::make_unique<Segment>();
    result->memory = memory;
    result->data = result->host_pointer = memory.handle;
    result->bytes = memory.size;
    return result;
}

std::unique_ptr<Segment> Host::create_segment(const SegmentSpec& spec, std::string& error) {
    return segment(spec, true, error);
}

std::unique_ptr<Segment> Host::open_segment(const SegmentSpec& spec, std::string& error) {
    return segment(spec, false, error);
}

std::unique_ptr<Segment> Host::wrap_tensor(const TensorMemory& tensor, std::string& error) {
    const auto address = reinterpret_cast<uintptr_t>(tensor.data);
    // A DLPack offset and the last byte must both fit the address space.
    if (tensor.index != cpu || tensor.dlpack != dlpack_type(kind()) || !address || !tensor.bytes ||
        tensor.byte_offset > UINTPTR_MAX - address ||
        tensor.bytes - 1 > UINTPTR_MAX - address - tensor.byte_offset) {
        error = "Invalid CPU tensor device or byte range.";
        return {};
    }
    auto result = std::make_unique<Segment>();
    auto& memory = result->memory;
    result->data = result->host_pointer = memory.handle =
        static_cast<unsigned char*>(tensor.data) + tensor.byte_offset;
    result->bytes = memory.size = tensor.bytes;
    memory.owner = tensor.owner;
    memory.transient = !memory.owner;  // a borrowed tensor expires when the call returns
    memory.read_only = true;           // a view must never write the framework tensor
    return result;
}

std::unique_ptr<Read> Host::read(const Segment& segment, const ReadSpec& spec, std::string& error) {
    // CPU work completes on return. A host read cannot honor a foreign queue.
    if (!segment.host_pointer || spec.ready.kind != ExternalSync::Drained || spec.stream) {
        error = "Host reads require CPU data and a complete producer write.";
        return {};
    }
    if (!spec.submit || !spec.submit(segment, nullptr)) {
        error = "Host read submission failed.";
        return {};
    }
    return std::make_unique<Completed>(segment.memory.owner);
}

bool Host::copy_to_host(const Segment& segment, void* destination, std::string& error) {
    if (!segment.host_pointer || !destination || segment.bytes > SIZE_MAX) {
        error = "A host copy needs addressable source and destination bytes.";
        return false;
    }
    std::memmove(destination, segment.host_pointer, static_cast<size_t>(segment.bytes));
    return true;
}

bool Host::copy_from_host(const void* source, Segment& segment, std::string& error) {
    if (segment.memory.read_only || !segment.host_pointer || !source || segment.bytes > SIZE_MAX) {
        error = "A host write needs a source and a writable segment.";
        return false;
    }
    std::memmove(segment.host_pointer, source, static_cast<size_t>(segment.bytes));
    return true;
}

}  // namespace host

DeviceAdapter& register_host() {
    static host::Host adapter;
    return adapter;
}

}  // namespace caliper::device
