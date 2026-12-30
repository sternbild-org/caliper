#include "compute/live/live_reader_control.h"

#include <utility>

namespace caliper_live {

ReaderControl::ReaderControl(std::unique_ptr<SessionConnection> connection, std::shared_ptr<void> control,
                             caliper::device::DeviceAdapter* streams)
    : ctl_(static_cast<CaliperLiveControl*>(control.get())), streams_(streams) {
    admission_ = std::make_shared<Admission>(Admission{std::move(connection), std::move(control)});
    session_ = cstr(ctl_->session, sizeof ctl_->session);
    script_ = cstr(ctl_->script, sizeof ctl_->script);
    pid_ = ctl_->client_pid;
    start_ms_ = ctl_->start_unix_ms;
}

bool ReaderControl::closed() const { return load_acquire(&ctl_->state) == CALIPER_LIVE_SESSION_CLOSED; }

void ReaderControl::heartbeat() {
    if (admitted()) store_release(&ctl_->viewer_heartbeat_ns, now_ns());
}

void ReaderControl::detach() { store_release(&ctl_->viewer_heartbeat_ns, (uint64_t)0); }

bool ReaderControl::read_table(uint64_t* seen, std::vector<StreamEntry>* table) const {
    const uint64_t g1 = load_acquire(&ctl_->generation);
    if (g1 == *seen || (g1 & 1)) return false;
    table->assign(ctl_->views, ctl_->views + CALIPER_LIVE_MAX_VIEWS);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (__atomic_load_n(&ctl_->generation, __ATOMIC_RELAXED) != g1) return false;
    *seen = g1;
    return true;
}

}  // namespace caliper_live
