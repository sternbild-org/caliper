// The fake attached run for AppSession tests.
#include "support/app_session_run_link.h"

#include "compute/live/live_source.h"
#include "protocol/net/json.h"

#include <cstdint>
#include <mutex>
#include <string>
#include <tuple>
#include <utility>

namespace caliper_test {

FakeLink::FakeLink() {
    ctl.run_state = "running";
    ctl.has_step = true;
    ctl.step = 12;
    ctl.version = 1;
    caliper_live::ControlParam lr;
    lr.name = "lr";
    lr.type = "number";
    lr.value = caliper_net::Json(0.01);
    lr.has_min = lr.has_max = true;
    lr.min = 1e-5;
    lr.max = 0.1;
    lr.log = true;
    lr.help = "learning rate";
    caliper_live::ControlParam batch;
    batch.name = "batch";
    batch.type = "integer";
    batch.value = caliper_net::Json(int64_t(32));
    batch.pending = caliper_net::Json(int64_t(64));
    caliper_live::ControlParam opt;
    opt.name = "optimizer";
    opt.type = "choice";
    opt.value = caliper_net::Json("adam");
    opt.choices = {"adam", "sgd"};
    ctl.params = {lr, batch, opt};
    caliper_live::ControlAction save;
    save.name = "save";
    save.help = "writes a checkpoint";
    ctl.actions = {save};
}

std::string FakeLink::param_error(const std::string& name) const {
    const auto it = param_errors.find(name);
    return it == param_errors.end() ? std::string() : it->second;
}

void FakeLink::show_refusal(const std::string& op, const std::string& n, const std::string& why, bool same_run) {
    std::lock_guard<std::mutex> lock(m);
    shown.emplace_back(op, n, why, same_run);
    shown_changed.notify_all();
}

std::tuple<std::string, std::string, std::string, bool> FakeLink::next_refusal() {
    std::unique_lock<std::mutex> lock(m);
    shown_changed.wait(lock, [&] { return !shown.empty(); });
    auto first = std::move(shown.front());
    shown.erase(shown.begin());
    return first;
}

bool FakeLink::attached() const {
    std::lock_guard<std::mutex> lock(m);
    return is_attached;
}

std::string FakeLink::script() const {
    std::lock_guard<std::mutex> lock(m);
    return name;
}

const caliper_live::Controls* FakeLink::controls() const {
    std::lock_guard<std::mutex> lock(m);
    return have ? &ctl : nullptr;
}

caliper_live::ControlAccess FakeLink::access() const {
    std::lock_guard<std::mutex> lock(m);
    return acc;
}

std::string FakeLink::send(const std::string& op, const std::string& n, const caliper_net::Json& value,
                 uint32_t count) {
    std::lock_guard<std::mutex> lock(m);
    if (!refuse.empty()) return refuse;
    sent.push_back({op, n, value.dump(), count});
    return "";
}

FakeLink::ActionResult FakeLink::action_result(const std::string& n) const {
    std::lock_guard<std::mutex> lock(m);
    const auto it = results.find(n);
    return it == results.end() ? ActionResult{} : it->second;
}

}  // namespace caliper_test
