// The fixture owns a copy at wrap. Host storage supplies the process mapping
// and synchronous reads. The caller serializes access and receives errors.
#include "compute/device/device_adapter.h"

#include <vector>

namespace caliper::device {
namespace {

class TestAdapter final : public DeviceAdapter {
    DeviceAdapter& host() const { return *find(CALIPER_DEV_CPU); }

public:
    CaliperDeviceKind kind() const override { return CALIPER_DEV_TEST; }
    std::vector<Info> probe() const override { return {{0, "Test", 0, 0, true}}; }
    Capabilities capabilities(int index) const override {
        auto caps = host().capabilities(index);
        caps.wraps_in_place = false;
        return caps;
    }
    std::unique_ptr<Segment> allocate(uint64_t bytes, void* device, std::string& error) override {
        return host().allocate(bytes, device, error);
    }
    std::unique_ptr<Segment> create_segment(const SegmentSpec& s, std::string& error) override {
        return host().create_segment(s, error);
    }
    std::unique_ptr<Segment> open_segment(const SegmentSpec& s, std::string& error) override {
        return host().open_segment(s, error);
    }
    std::unique_ptr<Segment> wrap_tensor(const TensorMemory& tensor, std::string& error) override {
        if (tensor.dlpack != dlpack_type(kind())) {
            error = "Unexpected test device.";
            return {};
        }
        auto input = tensor;
        input.dlpack = dlpack_type(host().kind());
        auto result = host().wrap_tensor(input, error);
        if (!result) return {};
        auto copy = std::make_shared<std::vector<unsigned char>>(result->bytes);
        if (!copy_to_host(*result, copy->data(), error)) return {};
        result->data = result->host_pointer = result->memory.handle = copy->data();
        result->memory.owner = copy;
        result->memory.transient = false;
        return result;
    }
    std::unique_ptr<Read> read(const Segment& s, const ReadSpec& spec, std::string& error) override {
        return host().read(s, spec, error);
    }
    bool copy_to_host(const Segment& s, void* dst, std::string& error) override {
        return host().copy_to_host(s, dst, error);
    }
};

}  // namespace

DeviceAdapter& register_test_adapter() {
    static TestAdapter adapter;
    return adapter;
}

}  // namespace caliper::device
