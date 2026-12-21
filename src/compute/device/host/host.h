#pragma once

#include "compute/device/device_adapter.h"

namespace caliper::device::host {

bool shared_segments();
std::shared_ptr<void> map(const SegmentSpec& spec, bool create, std::string& error);

class Host : public DeviceAdapter {
public:
    CaliperDeviceKind kind() const override { return CALIPER_DEV_CPU; }
    std::vector<Info> probe() const override;
    Capabilities capabilities(int index) const override;
    std::unique_ptr<Segment> allocate(uint64_t, void*, std::string&) override;
    std::unique_ptr<Segment> import_memory(const ExternalMemory&, int, std::string&, void*) override;
    std::unique_ptr<Segment> create_segment(const SegmentSpec&, std::string& error) override;
    std::unique_ptr<Segment> open_segment(const SegmentSpec&, std::string& error) override;
    std::unique_ptr<Segment> wrap_tensor(const TensorMemory&, std::string& error) override;
    std::unique_ptr<Read> read(const Segment&, const ReadSpec&, std::string& error) override;
    bool copy_to_host(const Segment&, void* destination, std::string& error) override;
    bool copy_from_host(const void* source, Segment&, std::string& error) override;
};

}  // namespace caliper::device::host
