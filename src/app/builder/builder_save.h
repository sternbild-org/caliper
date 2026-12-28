// BuilderSave keeps the copy offer and one pending instrument reply on the frame thread.
// The pane checks the document identity and handles the result.
#pragma once

#include "core/commands/command.h"

#include <functional>
#include <future>
#include <optional>
#include <string>

namespace caliper_host {

class BuilderSave {
public:
    using Offer = std::function<bool(const std::string&, std::function<void()>)>;

    void set_offer(Offer offer);
    bool offer_copy(const std::string& id, std::function<void()> save) const;
    bool pending() const { return reply_.has_value(); }
    void start(std::future<caliper_builder::CommandResult> reply);
    std::optional<caliper_builder::CommandResult> finish();

private:
    Offer offer_;
    std::optional<std::future<caliper_builder::CommandResult>> reply_;
};

}  // namespace caliper_host
