// live_run.cpp: opens the shared-memory session of another process as a Source.
#include "compute/live/shared_source.h"

namespace caliper_live {

std::shared_ptr<void> map_control(SessionConnection& connection, std::string* error) {
    std::string reason;
    caliper::device::SegmentFile file{connection.control()};
    auto segment = caliper::device::find(CALIPER_DEV_CPU)->open_segment({{}, ctl_bytes(), 0, &file}, reason);
    connection.close_control();
    if (!segment) {
        *error = "control backing: " + reason;
        return {};
    }
    auto control = std::move(segment->memory.owner);
    const auto* ctl = static_cast<const CaliperLiveControl*>(control.get());
    // The connection already gave the version.
    if (ctl->magic != CALIPER_LIVE_CTL_MAGIC || ctl->version != CALIPER_LIVE_PROTOCOL_VERSION ||
        ctl->struct_size < sizeof(CaliperLiveControl) || ctl->entry_size != sizeof(CaliperLiveViewEntry) ||
        ctl->max_views != CALIPER_LIVE_MAX_VIEWS || ctl->client_pid <= 0 ||
        cstr(ctl->session, sizeof ctl->session) != connection.session()) {
        *error = "session '" + connection.session() + "': control layout mismatch";
        return {};
    }
    return control;
}

std::unique_ptr<Source> open_shm_source(std::unique_ptr<SessionConnection> connection, void* native_device,
                                        std::string* error) {
    auto* adapter = caliper::device::local_storage(*error);
    if (!adapter) return {};
    // A graphics import requires the viewer's own device, even on a multi-device host.
    if (caliper::device::description(adapter->kind())->supports(caliper::device::Export::NativeBuffer) &&
        !native_device) {
        *error = "no renderer device";
        return {};
    }
    auto control = map_control(*connection, error);
    if (!control) return {};
    auto device = adapter->native_device(native_device, nullptr).handle;
    return std::make_unique<ShmSource>(std::move(connection), std::move(control), *adapter, std::move(device), nullptr);
}

}  // namespace caliper_live
