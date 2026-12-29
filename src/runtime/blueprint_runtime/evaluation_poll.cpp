// A pending evaluation keeps the receipt of the original command.
#include "runtime/blueprint_runtime/evaluation_poll.h"

#include "protocol/caliper_codes.gen.h"

namespace caliper_host::stroke {
namespace cb = caliper_builder;

bool advance_evaluation(cb::CommandInvocation& poll, const Receipt& receipt, const cb::CommandResult& result) {
    if (result.ok && result.result().value("pending", false)) {
        poll.args = {{"request_id", result.result().at("request_id")}};
        return true;
    }
    if (receipt) {
        // Only a poll has a transport ID. A full queue never ran that poll.
        if (result.error.code == caliper_codes::kCommandQueueFull && poll.args.contains("request_id")) return true;
        *receipt = result.ok;
    }
    return false;
}

}  // namespace caliper_host::stroke
