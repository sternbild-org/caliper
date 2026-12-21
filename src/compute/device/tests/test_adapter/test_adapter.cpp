#include "compute/device/host/host.h"

#include <vector>

namespace caliper::device {
namespace {

// Exercise the copy path with a second CPU implementation. A changed source
// after wrap must leave the captured bytes intact.
class TestAdapter final : public host::Host {
public:
    Capabilities capabilities(int index) const override {
        auto caps = Host::capabilities(index);
        caps.wraps_in_place = false;
        return caps;
    }

    std::unique_ptr<Segment> wrap_tensor(const TensorMemory& tensor, std::string& error) override {
        auto result = Host::wrap_tensor(tensor, error);
        if (!result) return {};
        auto copy = std::make_shared<std::vector<unsigned char>>(result->bytes);
        if (!copy_to_host(*result, copy->data(), error)) return {};
        result->data = result->host_pointer = result->memory.handle = copy->data();
        result->memory.owner = copy;
        result->memory.transient = false;
        return result;
    }
};

}  // namespace

DeviceAdapter& register_test_adapter() {
    static TestAdapter adapter;
    return adapter;
}

}  // namespace caliper::device
