// The frame thread keeps piece commands until the session returns their results.
#pragma once

#include "runtime/blueprint_runtime/evaluation_poll.h"

#include <core/commands/command.h>

#include <cstdint>
#include <future>
#include <string>
#include <vector>

namespace caliper_builder {
struct PageFrame;
class Session;
}

namespace caliper_host {

class BlueprintRuntime;

// Linked receipts update the pen before it draws. Other commands keep their
// order in the same outbox and report their results after submission.
class PendingPieceCommands {
public:
    void session_changed();
    void before_draw(caliper_builder::Session& session, BlueprintRuntime& runtime,
                     const caliper_builder::PageFrame* page);
    void after_draw(caliper_builder::Session& session, BlueprintRuntime& runtime,
                    const caliper_builder::PageFrame* page);

private:
    struct PieceCommand {
        std::string panel, name;
        std::uint64_t generation = 0;
        std::shared_future<caliper_builder::CommandResult> result;
        bool combined = false;
        std::string evaluation_lane;
        caliper_builder::CommandInvocation poll;
        stroke::Receipt receipt;
    };
    std::vector<PieceCommand> commands_;

    void advance(caliper_builder::Session& session, BlueprintRuntime& runtime,
                 const caliper_builder::PageFrame* page, bool linked);
};

}  // namespace caliper_host
