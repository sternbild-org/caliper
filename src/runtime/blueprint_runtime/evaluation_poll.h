// The display thread advances a request until its terminal reply.
#pragma once

#include <core/commands/command.h>

#include <memory>
#include <optional>

namespace caliper_host::stroke {

// A receipt stays with the exact submitted command through the existing
// pending control polls. Only the display thread reads and writes it.
using Receipt = std::shared_ptr<std::optional<bool>>;

// Return true when the page must submit the poll on this pass.
bool advance_evaluation(caliper_builder::CommandInvocation& poll, const Receipt& receipt,
                        const caliper_builder::CommandResult& result);

}  // namespace caliper_host::stroke
