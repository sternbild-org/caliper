#include "compute/live/shared_source.h"
#include "compute/live/platform/live_metal_mac.h"

namespace caliper_live {
bool shm_size_ok(const struct stat& st, uint64_t len) {
    if (!mapping_length_ok(len) || st.st_size < (off_t)len) return false;
    return true;
}

int reserve_backing(int, uint64_t) { return 0; }  // The POSIX object already has its final length.

namespace {

class MacSource final : public ShmSource {
public:
    MacSource(const std::string& session, void* device)
        : ShmSource(session), device_(retain_metal_device(device)) {}

    ~MacSource() override { detach(true); }

    // The control contains the viewer heartbeat and PID. No file lock is necessary.
    bool prepare(const std::string&, const struct stat&) override { return true; }

    std::string claim(const CaliperLiveControl& ctl) override {
        const int32_t vp = load_acquire(&ctl.viewer_pid);
        const uint64_t hb = load_acquire(&ctl.viewer_heartbeat_ns);
        const uint64_t now = now_ns();
        if (vp > 0 && vp != (int32_t)getpid() && pid_alive(vp) && hb &&
            (now < hb || now - hb < CALIPER_LIVE_ATTACH_WINDOW_NS))
            return "session is being viewed by pid " + std::to_string(vp) + " (one viewer per session)";
        return {};
    }

private:
    void begin() override {}
    bool admitted() const override { return true; }
    bool producer_present() const override { return pid_alive(pid_); }
    bool control_has_name() const override { return true; }  // The control stays mapped for this source.
    bool attach_buffer(const std::shared_ptr<void>& mapping, size_t len, std::shared_ptr<void>& buffer) override {
        buffer = wrap_metal_mapping(device_.get(), mapping, len);
        return static_cast<bool>(buffer);
    }

    std::shared_ptr<void> device_;
};

}  // namespace

std::unique_ptr<ShmSource> make_reader(const std::string& session, void* device, std::string* error) {
    if (!device) {
        *error = "no Metal device";
        return {};
    }
    return std::make_unique<MacSource>(session, device);
}

}  // namespace caliper_live
