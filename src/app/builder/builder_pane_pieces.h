// BuilderPieceCommands tracks one piece request and its result on the frame thread.
// The pane reports errors and sends the source to the dialog.
#pragma once

#include "core/commands/command.h"

#include <future>
#include <optional>

namespace caliper_host {

class BuilderPort;

class BuilderPieceCommands {
public:
    void submit(BuilderPort& port, caliper_builder::CommandInvocation command);
    bool pending() const { return reply_.has_value(); }
    std::optional<caliper_builder::CommandResult> finish();
    bool take_source();
    bool reading() const { return reading_; }
    bool changed() const { return changed_; }
    void clear_change() { changed_ = false; }

private:
    bool reading_ = false, source_ready_ = false, changed_ = false;
    std::optional<std::future<caliper_builder::CommandResult>> reply_;
};

}  // namespace caliper_host
