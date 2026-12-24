#include "compute/live/shared_source.h"
#include "protocol/base/process_exit_mac.h"

namespace caliper_live {
bool shm_size_ok(const struct stat& st, uint64_t len) {
    if (!mapping_length_ok(len) || st.st_size < (off_t)len) return false;
    return true;
}

namespace {

class MacSource final : public ShmSource {
public:
    using ShmSource::ShmSource;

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
        producer_exited_ = caliper::watch_exit(ctl.client_pid);
        if (!producer_exited_)
            return "Cannot watch the producer process: " + std::string(std::strerror(errno));
        return {};
    }

private:
    std::function<bool()> producer_exited_;
    void begin() override {}
    bool admitted() const override { return true; }
    bool producer_present() const override { return !producer_exited_(); }
    bool control_has_name() const override { return true; }  // The control stays mapped for this source.
};

}  // namespace

std::unique_ptr<ShmSource> make_reader(const std::string& session, caliper::device::DeviceAdapter& adapter,
                                       std::shared_ptr<void> device) {
    return std::make_unique<MacSource>(session, adapter, std::move(device));
}

}  // namespace caliper_live
