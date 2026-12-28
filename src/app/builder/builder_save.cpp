// The pane can take the reply once the command queue completes the save.
#include "app/builder/builder_save.h"

#include <chrono>
#include <utility>

namespace caliper_host {

void BuilderSave::set_offer(Offer offer) { offer_ = std::move(offer); }

bool BuilderSave::offer_copy(const std::string& id, std::function<void()> save) const {
    return offer_ && offer_(id, std::move(save));
}

void BuilderSave::start(std::future<caliper_builder::CommandResult> reply) {
    reply_ = std::move(reply);
}

std::optional<caliper_builder::CommandResult> BuilderSave::finish() {
    if (!reply_ || reply_->wait_for(std::chrono::seconds(0)) != std::future_status::ready) return std::nullopt;
    auto result = reply_->get();
    reply_.reset();
    return result;
}

}  // namespace caliper_host
