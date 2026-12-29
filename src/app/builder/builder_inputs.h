// BuilderInputs keeps command history and delivers edit replies in order on the frame thread.
// The pane applies each reply to its document and selection.
#pragma once

#include "app/builder/builder_plan.h"
#include "core/commands/command.h"
#include "core/error.h"

#include <deque>
#include <future>
#include <optional>
#include <vector>

namespace caliper_host {

class BuilderInputs {
public:
    struct Reply {
        caliper_builder::CommandResult result;
        bool changes_document;
        std::optional<PanePlan> plan;
    };

    void track(std::future<caliper_builder::CommandResult> result, bool changes_document,
               std::optional<PanePlan> plan = std::nullopt);
    bool document_pending() const;
    std::optional<Reply> take();

    void record_sent(const caliper_builder::CommandInvocation& inv);
    const std::vector<caliper_builder::CommandInvocation>& sent() const { return sent_; }
    caliper_builder::CommandOrigin origin() const { return origin_; }
    void set_origin(caliper_builder::CommandOrigin origin);
    const caliper_builder::Error& error() const { return error_; }
    void set_error(caliper_builder::Error error);

private:
    struct PendingInput {
        std::future<caliper_builder::CommandResult> result;
        bool changes_document;
        std::optional<PanePlan> plan;
    };
    std::deque<PendingInput> inputs_;
    caliper_builder::Error error_;
    std::vector<caliper_builder::CommandInvocation> sent_;
    caliper_builder::CommandOrigin origin_ = caliper_builder::CommandOrigin::builder;
};

}  // namespace caliper_host
