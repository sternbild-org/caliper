// A piece request stays pending until the frame thread can take its reply.
#include "app/builder/builder_pane_pieces.h"

#include "app/builder/builder_port.h"

#include <chrono>
#include <utility>

namespace caliper_host {

void BuilderPieceCommands::submit(BuilderPort& port, caliper_builder::CommandInvocation command) {
    reading_ = command.name == "piece.show";
    source_ready_ = changed_ = false;
    reply_ = port.submit(std::move(command));
}

std::optional<caliper_builder::CommandResult> BuilderPieceCommands::finish() {
    if (!reply_ || reply_->wait_for(std::chrono::seconds(0)) != std::future_status::ready) return std::nullopt;
    auto reply = reply_->get();
    reply_.reset();
    if (reply.ok) {
        if (reading_) source_ready_ = true;
        else changed_ = true;
    }
    return reply;
}

bool BuilderPieceCommands::take_source() {
    if (!source_ready_) return false;
    source_ready_ = false;
    return true;
}

}  // namespace caliper_host
