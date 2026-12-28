// Only the first pending input can supply the next reply.
#include "app/builder/builder_inputs.h"

#include <algorithm>
#include <chrono>
#include <utility>

namespace caliper_host {

using caliper_builder::CommandInvocation;
using caliper_builder::CommandResult;
using caliper_builder::Error;

void BuilderInputs::record_sent(const CommandInvocation& inv) {
    sent_.push_back(inv);
    if (sent_.size() > 256) sent_.erase(sent_.begin());
}

void BuilderInputs::track(std::future<CommandResult> result, bool changes_document, std::optional<PanePlan> plan) {
    inputs_.push_back({std::move(result), changes_document, std::move(plan)});
}

bool BuilderInputs::document_pending() const {
    return std::any_of(inputs_.begin(), inputs_.end(), [](const PendingInput& input) { return input.changes_document; });
}

std::optional<BuilderInputs::Reply> BuilderInputs::take() {
    // The frame must return to the drain before it can observe a pending result.
    if (inputs_.empty() || inputs_.front().result.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return std::nullopt;
    auto& input = inputs_.front();
    Reply reply{input.result.get(), input.changes_document, std::move(input.plan)};
    inputs_.pop_front();
    return reply;
}

void BuilderInputs::set_origin(caliper_builder::CommandOrigin origin) {
    origin_ = origin;
}

void BuilderInputs::set_error(Error error) {
    error_ = std::move(error);
}

}  // namespace caliper_host
